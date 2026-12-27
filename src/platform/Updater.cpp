#include "Updater.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

namespace {
constexpr qint64 kMaxInstaller = qint64(600) << 20;

QList<int> parts(QString v) {
    if (v.startsWith('v', Qt::CaseInsensitive))
        v.remove(0, 1);
    QList<int> out;
    for (const QString& p : v.section(QRegularExpression("[-+]"), 0, 0).split('.'))
        out << p.toInt();
    while (out.size() < 3)
        out << 0;
    return out.mid(0, 3);
}

QString hashOf(QIODevice& f) {
    QCryptographicHash h(QCryptographicHash::Sha256);
    return h.addData(&f) ? QString::fromLatin1(h.result().toHex()) : QString();
}

unsigned long launchInstaller(const QString& file) {
    // The installer waits for this process to end, shows only its progress and starts the new version.
    const std::wstring path = QDir::toNativeSeparators(file).toStdWString();
    SHELLEXECUTEINFOW e{sizeof(e)};
    e.fMask = SEE_MASK_NOASYNC;
    e.lpFile = path.c_str();
    e.lpParameters = L"/SILENT /RELAUNCH=1";
    e.nShow = SW_SHOWNORMAL;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const DWORD error = ShellExecuteExW(&e) ? 0 : GetLastError();
    if (SUCCEEDED(com))
        CoUninitialize();
    return error;
}
} // namespace

bool Updater::newer(const QString& candidate, const QString& current) { return parts(candidate) > parts(current); }

Updater::Release Updater::parse(const QByteArray& json, const QString& current, bool allowLoopback) {
    Release r;
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    static const QRegularExpression version("^[vV]?(\\d{1,4}(\\.\\d{1,4}){1,3})$");
    const auto match = version.match(o.value("tag_name").toString());
    if (!match.hasMatch() || o.value("draft").toBool() || o.value("prerelease").toBool() ||
        !newer(match.captured(1), current))
        return r;
    r.version = match.captured(1);
    static const QRegularExpression setup("^SyncPlay-Setup-[0-9.]+\\.exe$", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression digest("^sha256:([0-9a-fA-F]{64})$");
    for (const QJsonValue& v : o.value("assets").toArray()) {
        const QJsonObject a = v.toObject();
        const QUrl url(a.value("browser_download_url").toString(), QUrl::StrictMode);
        const auto sum = digest.match(a.value("digest").toString());
        const bool trusted = (url.scheme() == QLatin1String("https") && url.host() == QLatin1String("github.com") &&
                              url.path().startsWith(QLatin1String("/AMIRSRAD/SyncPlay/releases/download/"))) ||
                             (allowLoopback && QHostAddress(url.host()).isLoopback());
        const qint64 size = a.value("size").toInteger();
        if (!setup.match(a.value("name").toString()).hasMatch() || !sum.hasMatch() || !trusted || size <= 0 || size > kMaxInstaller)
            continue;
        r.installerUrl = url.toString(QUrl::FullyEncoded);
        r.sha256 = sum.captured(1).toLower();
        r.size = size;
        break;
    }
    return r;
}

Updater::Updater(QString api, QString folder, QString current)
    : m_api(std::move(api)), m_folder(std::move(folder)), m_current(std::move(current)) {}

Updater::~Updater() { cancel(); }

void Updater::cancel() {
    if (m_cancel)
        *m_cancel = true;
}

void Updater::check(std::function<void(bool, const Release&)> done) {
    Http::Request r;
    r.url = m_api;
    r.maxBytes = 2 << 20;
    r.headers = {{"Accept", "application/vnd.github+json"}};
    const bool local = QHostAddress(QUrl(m_api).host()).isLoopback();
    Http::start(r, [done = std::move(done), current = m_current, local](const Http::Reply& reply) {
        const bool ok = reply.status == 200 && reply.complete && QJsonDocument::fromJson(reply.body).isObject();
        done(ok, ok ? parse(reply.body, current, local) : Release());
    });
}

void Updater::download(const Release& r, std::function<void(double)> progress,
                       std::function<void(const QString&, const QString&)> done) {
    cancel();
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    if (r.installerUrl.isEmpty() || r.sha256.size() != 64)
        return done({}, QCoreApplication::translate("Updater", "This version can't be installed from here. Get it from the SyncPlay page."));
    struct Work {
        QFile file;
        QCryptographicHash hash{QCryptographicHash::Sha256};
        qint64 got = 0, shown = 0;
        bool disk = true;
    };
    auto work = std::make_shared<Work>();
    QDir(m_folder).removeRecursively(); // leftovers of earlier updates
    QDir().mkpath(m_folder);
    const QString target = m_folder + "/SyncPlay-Setup-" + r.version + ".exe";
    work->file.setFileName(target + ".part");
    if (!work->file.open(QIODevice::WriteOnly))
        return done({}, QCoreApplication::translate("Updater", "The update couldn't be saved. Check that the disk isn't full."));
    Http::Request q;
    q.url = r.installerUrl;
    q.maxBytes = r.size;
    q.cancel = m_cancel;
    q.sink = [work, progress = std::move(progress), size = r.size, cancel = m_cancel](const char* data, qint64 n, qint64) {
        if (work->file.write(data, n) != n)
            return work->disk = false;
        work->hash.addData(QByteArrayView(data, n));
        work->got += n;
        if (progress && work->got - work->shown > size / 200) {
            work->shown = work->got;
            QMetaObject::invokeMethod(qApp, [progress, cancel, p = double(work->got) / double(size)] {
                if (!*cancel)
                    progress(p);
            }, Qt::QueuedConnection);
        }
        return true;
    };
    Http::start(q, [work, target, r, done = std::move(done)](const Http::Reply& reply) {
        const bool flushed = work->file.flush();
        work->file.close();
        QString error;
        if (!work->disk || !flushed)
            error = QCoreApplication::translate("Updater", "The update couldn't be saved. Check that the disk isn't full.");
        else if (reply.status != 200 || !reply.complete)
            error = QCoreApplication::translate("Updater", "The download stopped. Check your internet connection and try again.");
        else if (work->got != r.size || QString::fromLatin1(work->hash.result().toHex()) != r.sha256)
            error = QCoreApplication::translate("Updater", "The downloaded update is damaged, so it was deleted. Try again later.");
        QFile::remove(target);
        if (error.isEmpty() && !work->file.rename(target))
            error = QCoreApplication::translate("Updater", "The update couldn't be saved. Check that the disk isn't full.");
        if (!error.isEmpty())
            work->file.remove();
        done(error.isEmpty() ? target : QString(), error);
    });
}

QString Updater::run(const QString& file, const QString& sha256, const std::function<unsigned long(const QString&)>& launch) {
    // Open while it starts: others may read it, nobody can write, replace or delete it.
    const HANDLE lock = CreateFileW(QDir::toNativeSeparators(file).toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const QString damaged = QCoreApplication::translate("Updater", "The downloaded update is damaged, so it was not started. Try again later.");
    if (lock == INVALID_HANDLE_VALUE)
        return damaged;
    QFile f(file);
    QString result = damaged;
    if (sha256.size() == 64 && f.open(QIODevice::ReadOnly) && hashOf(f) == sha256.toLower()) {
        f.close();
        const unsigned long error = launch ? launch(file) : launchInstaller(file);
        result = error == 0                  ? QString()
                 : error == ERROR_CANCELLED ? QStringLiteral("cancelled")
                                            : QCoreApplication::translate("Updater", "Windows didn't start the installer (error %1).").arg(error);
    }
    CloseHandle(lock);
    return result;
}
