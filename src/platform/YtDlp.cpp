#include "YtDlp.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <memory>
#include <vector>
#include <windows.h>

#include "Http.h"

#pragma comment(lib, "version.lib")

namespace {
constexpr qint64 kMaxSize = qint64(120) << 20; // it has 23 MB now

QString tr(const char* text) { return QCoreApplication::translate("YtDlp", text); }

QString hashOf(const QString& path) {
    QFile f(path);
    QCryptographicHash h(QCryptographicHash::Sha256);
    return f.open(QIODevice::ReadOnly) && h.addData(&f) ? QString::fromLatin1(h.result().toHex()) : QString();
}

// "2026.12.12", nightly builds have a fourth part. Empty when it is something else.
QString versionIn(const QString& text) {
    static const QRegularExpression version("^\\s*(20\\d\\d\\.\\d{1,2}\\.\\d{1,2}(\\.\\d+)?)\\b");
    return version.match(text).captured(1);
}

// What the program itself answers. The first start takes a while: it unpacks itself, and the
// virus scanner reads it.
QString ask(const QString& exe) {
    QProcess p;
    p.setProgram(exe);
    p.setArguments({"--ignore-config", "--version"});
    p.setWorkingDirectory(QFileInfo(exe).path());
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= CREATE_NO_WINDOW; });
    p.start(QIODevice::ReadOnly);
    if (!p.waitForFinished(90000)) {
        p.kill();
        p.waitForFinished(5000);
        return {};
    }
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0 ? versionIn(QString::fromUtf8(p.readAllStandardOutput())) : QString();
}

std::wstring native(const QString& path) { return QDir::toNativeSeparators(path).toStdWString(); }

// In one step where possible. A copy that runs right now can't be replaced, but it can be renamed.
bool putInPlace(const QString& from, const QString& to) {
    if (MoveFileExW(native(from).c_str(), native(to).c_str(), MOVEFILE_REPLACE_EXISTING))
        return true;
    const QString aside = to + ".old";
    if (!MoveFileExW(native(to).c_str(), native(aside).c_str(), MOVEFILE_REPLACE_EXISTING))
        return false;
    if (MoveFileExW(native(from).c_str(), native(to).c_str(), 0))
        return true;
    MoveFileExW(native(aside).c_str(), native(to).c_str(), 0);
    return false;
}
} // namespace

QString YtDlp::versionOf(const QString& exe) {
    const std::wstring path = native(exe);
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    std::vector<char> data(size);
    if (!size || !GetFileVersionInfoW(path.c_str(), 0, size, data.data()))
        return {};
    VS_FIXEDFILEINFO* info = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &bytes) || bytes < sizeof(*info))
        return {};
    return versionIn(QString::asprintf("%u.%02u.%02u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS)));
}

YtDlp::Result YtDlp::update(const QString& source, const QString& folder, const QString& current,
                            const std::function<void(double)>& progress) {
    Result out;
    const auto fail = [&](const QString& why) { out.error = why; return out; };
    const QString offline = tr("yt-dlp couldn't be downloaded. Check your internet connection and try again.");

    Http::Request list;
    list.url = source + "/SHA2-256SUMS";
    list.maxBytes = 1 << 20;
    const Http::Reply sums = Http::get(list);
    if (sums.status != 200 || !sums.complete)
        return fail(offline);
    static const QRegularExpression line("^([0-9a-fA-F]{64})[ \\t]+\\*?yt-dlp\\.exe\\r?$", QRegularExpression::MultilineOption);
    const QString wanted = line.match(QString::fromUtf8(sums.body)).captured(1).toLower();
    if (wanted.isEmpty())
        return fail(tr("The yt-dlp page looks different than expected, so nothing was changed. Try again later."));
    if (!current.isEmpty() && hashOf(current) == wanted) {
        out.version = versionOf(current);
        out.same = true;
        return out;
    }

    const QString target = folder + "/yt-dlp.exe", fresh = folder + "/yt-dlp.new.exe";
    QDir().mkpath(folder);
    QFile::remove(target + ".old"); // from an earlier update, when it was still running
    struct Cleanup { QString file; ~Cleanup() { QFile::remove(file); } } cleanup{fresh};
    {
        QFile file(fresh);
        if (!file.open(QIODevice::WriteOnly))
            return fail(tr("yt-dlp couldn't be saved. Check that the disk isn't full."));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        bool disk = true;
        qint64 got = 0, shown = 0;
        Http::Request get;
        get.url = source + "/yt-dlp.exe";
        get.maxBytes = kMaxSize;
        get.sink = [&](const char* data, qint64 n, qint64 total) {
            if (file.write(data, n) != n)
                return disk = false;
            hash.addData(QByteArrayView(data, n));
            got += n;
            if (progress && total > 0 && got - shown > total / 100) {
                shown = got;
                progress(double(got) / double(total));
            }
            return true;
        };
        const Http::Reply reply = Http::get(get);
        if (!disk || !file.flush())
            return fail(tr("yt-dlp couldn't be saved. Check that the disk isn't full."));
        if (reply.status != 200 || !reply.complete)
            return fail(offline);
        if (QString::fromLatin1(hash.result().toHex()) != wanted)
            return fail(tr("The downloaded yt-dlp is damaged, so it was deleted. Try again later."));
    }
    out.version = ask(fresh);
    if (out.version.isEmpty())
        return fail(tr("The new yt-dlp doesn't start on this computer, so the old one stays."));
    if (!putInPlace(fresh, target)) {
        out.version.clear();
        return fail(tr("yt-dlp couldn't be replaced. Close the video that uses it and try again."));
    }
    return out;
}
