#include "SubtitleSearch.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJSEngine>
#include <QSaveFile>
#include <QUrl>
#include <QtEndian>
#include <thread>

#include "App.h"
#include "Http.h"
#include "LibraryStore.h"
#include "Links.h"
#include "MpvPlayer.h"
#include "Settings.h"
#include "SubtitleRules.h"

// --- The parts that need no player (tested on their own) ------------------------------------------

QString SubtitleRules::fingerprint(const QString& path) {
    constexpr qint64 chunk = 64 * 1024;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() < chunk)
        return {};
    quint64 hash = quint64(f.size());
    for (const qint64 at : {qint64(0), f.size() - chunk}) {
        if (!f.seek(at))
            return {};
        const QByteArray part = f.read(chunk);
        if (part.size() != chunk)
            return {};
        for (int i = 0; i < chunk; i += 8)
            hash += qFromLittleEndian<quint64>(part.constData() + i); // wrapping is part of the method
    }
    return QStringLiteral("%1").arg(hash, 16, 16, QLatin1Char('0'));
}

QString SubtitleRules::query(const QString& fingerprint, const QString& words, const QString& languages) {
    // OpenSubtitles wants its parameters lower case and in alphabetical order.
    QStringList codes = languages.toLower().split(',', Qt::SkipEmptyParts);
    for (QString& c : codes)
        c = c.trimmed();
    codes.sort();
    const auto enc = [](const QString& s) { return QString::fromLatin1(QUrl::toPercentEncoding(s)); };
    QStringList q;
    if (!codes.isEmpty())
        q << "languages=" + enc(codes.join(','));
    if (!fingerprint.isEmpty())
        q << "moviehash=" + fingerprint;
    q << "order_by=download_count" << "order_direction=desc";
    if (!words.isEmpty())
        q << "query=" + enc(words.toLower().left(200));
    return q.join('&');
}

QVariantList SubtitleRules::results(const QByteArray& json, bool* ok) {
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    *ok = doc.object().value("data").isArray();
    struct Row { QVariantMap map; bool exact; qint64 downloads; };
    QList<Row> rows;
    for (const QJsonValue& v : doc.object().value("data").toArray()) {
        const QJsonObject a = v.toObject().value("attributes").toObject();
        const QJsonObject file = a.value("files").toArray().first().toObject();
        const qint64 id = file.value("file_id").toInteger();
        if (id <= 0)
            continue;
        QString name = a.value("release").toString().trimmed();
        if (name.isEmpty())
            name = file.value("file_name").toString();
        const bool exact = a.value("moviehash_match").toBool();
        const qint64 downloads = std::max<qint64>(0, a.value("download_count").toInteger());
        rows << Row{{{"id", QString::number(id)}, {"language", a.value("language").toString().left(12)},
                     {"name", name.left(300)}, {"downloads", downloads}, {"exact", exact}}, exact, downloads};
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.exact != b.exact ? a.exact : a.downloads > b.downloads;
    });
    QVariantList out;
    for (const Row& r : rows.mid(0, 50))
        out << r.map;
    return out;
}

QString SubtitleRules::safeName(const QString& suggested, const QString& id) {
    // The name comes from strangers: keep it readable, never let it become a path or a program.
    QString name = suggested;
    for (QChar& c : name)
        if (c.unicode() < 0x20 || QStringLiteral("\\/:*?\"<>|%").contains(c))
            c = '_';
    QString suffix = QFileInfo(name).suffix().toLower();
    if (Links::isSubtitle("x." + suffix))
        name.chop(suffix.size() + 1);
    else
        suffix = "srt";
    name = name.trimmed().left(100);
    while (name.startsWith('.'))
        name.remove(0, 1);
    return (name.isEmpty() ? QStringLiteral("subtitles") : name) + '-' + id + '.' + suffix;
}

// ----------------------------------------------------------------------------------------------------

struct SubtitleSearch::Private {
    QString state = QStringLiteral("idle"), message;
    QVariantList results;
    Http::Cancel searching;
    QString film; // the film the search was for
    // A download goes on when the window is closed or another search starts.
    bool downloading = false;

    Http::Cancel restartSearch() {
        if (searching)
            *searching = true;
        return searching = std::make_shared<std::atomic<bool>>(false);
    }
    static QString api() {
        const QString test = qEnvironmentVariable("SYNCPLAY_OPENSUBS_URL"); // tests: a local fake
        return QHostAddress(QUrl(test).host()).isLoopback() ? test : QStringLiteral("https://api.opensubtitles.com/api/v1");
    }
    static Http::Request request(const QString& path) {
        Http::Request r;
        r.url = api() + path;
        r.agent = QStringLiteral("SyncPlay v" SYNCPLAY_VERSION);
        r.headers = {{"Api-Key", Settings::instance()->openSubsApiKey()}, {"Accept", "application/json"}};
        return r;
    }
};

SubtitleSearch::SubtitleSearch(QObject* parent) : QObject(parent), d(new Private) {}
SubtitleSearch::~SubtitleSearch() = default;

SubtitleSearch* SubtitleSearch::instance() {
    static auto* s = new SubtitleSearch;
    return s;
}

SubtitleSearch* SubtitleSearch::create(QQmlEngine*, QJSEngine*) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

QString SubtitleSearch::state() const { return d->state; }
QString SubtitleSearch::message() const { return d->message; }
QVariantList SubtitleSearch::results() const { return d->results; }

void SubtitleSearch::set(const QString& state, const QString& message) {
    d->state = state;
    d->message = message;
    emit changed();
}

QString SubtitleSearch::found() const {
    return d->results.size() == 1 ? tr("1 subtitle found") : tr("%1 subtitles found").arg(d->results.size());
}

static QString explain(const Http::Reply& r) {
    switch (r.status) {
    case 0: return SubtitleSearch::tr("Couldn't reach OpenSubtitles. Check your internet connection.");
    case 401:
    case 403: return SubtitleSearch::tr("OpenSubtitles didn't accept your key. Check it in Settings, Subtitles.");
    case 406: return SubtitleSearch::tr("You have used up today's free downloads at OpenSubtitles. Try again tomorrow.");
    case 429: return SubtitleSearch::tr("OpenSubtitles is busy. Wait a few seconds and try again.");
    default: return SubtitleSearch::tr("OpenSubtitles has a problem right now (code %1). Try again later.").arg(r.status);
    }
}

void SubtitleSearch::search(const QString& words) {
    MpvPlayer* player = MpvPlayer::instance();
    if (Settings::instance()->openSubsApiKey().isEmpty())
        return set("error", tr("Searching needs your own free key from opensubtitles.com. Add it in Settings, Subtitles."));
    if (words.trimmed().isEmpty() && !player->hasMedia())
        return set("error", tr("Open a film first, or type its name."));
    const Http::Cancel cancel = d->restartSearch();
    d->results.clear();
    d->film = player->path();
    set("searching", tr("Searching…"));

    const QString film = words.trimmed().isEmpty() ? player->path() : QString();
    const bool local = !film.isEmpty() && !film.contains(QLatin1String("://"));
    const QString text = !words.trimmed().isEmpty() ? words.trimmed() : local ? LibraryStore::titleOf(film) : player->title();
    Http::Request r = Private::request("/subtitles?");
    r.cancel = cancel;
    std::thread([this, r, film, local, text, cancel, languages = Settings::instance()->openSubsLanguages()]() mutable {
        // Reads the disk, so it belongs here too.
        r.url += SubtitleRules::query(local ? SubtitleRules::fingerprint(film) : QString(), text, languages);
        const Http::Reply reply = Http::get(r);
        QMetaObject::invokeMethod(this, [this, reply, cancel] {
            if (*cancel)
                return;
            bool ok = false;
            if (reply.status == 200)
                d->results = SubtitleRules::results(reply.body, &ok);
            if (reply.status != 200)
                set("error", explain(reply));
            else if (!ok)
                set("error", tr("OpenSubtitles sent an answer SyncPlay doesn't understand. Try again later."));
            else if (d->results.isEmpty())
                set("idle", tr("No subtitles found. Try the film's name in other words, or another language."));
            else
                set("results", found());
        }, Qt::QueuedConnection);
    }).detach();
}

void SubtitleSearch::download(const QString& id) {
    bool number = false;
    const qint64 file = id.toLongLong(&number);
    if (!number || d->downloading)
        return;
    d->downloading = true;
    set("downloading", tr("Downloading…"));
    Http::Request ask = Private::request("/download");
    ask.body = QJsonDocument(QJsonObject{{"file_id", file}}).toJson(QJsonDocument::Compact);
    const QString folder = Settings::dataDir() + "/subtitles";
    std::thread([this, ask, id, folder, film = d->film] {
        QString error, path;
        const Http::Reply answer = Http::get(ask);
        const QJsonObject o = QJsonDocument::fromJson(answer.body).object();
        const QString link = o.value("link").toString();
        if (answer.status != 200 || link.isEmpty()) {
            error = explain(answer);
            if (answer.status == 200)
                error = tr("OpenSubtitles refused the download. Try another one.");
        } else {
            Http::Request get;
            get.url = link; // https only, checked in Http
            const Http::Reply data = Http::get(get);
            if (data.status != 200 || !data.complete || data.body.isEmpty())
                error = tr("The download stopped. Try again, or pick another one.");
            else {
                QDir().mkpath(folder);
                path = folder + '/' + SubtitleRules::safeName(o.value("file_name").toString(), id);
                QSaveFile f(path);
                if (!f.open(QIODevice::WriteOnly) || f.write(data.body) != data.body.size() || !f.commit())
                    error = tr("The subtitles couldn't be saved. Check that the disk isn't full.");
                // Old downloads; the ones in use are never this old.
                const QDateTime old = QDateTime::currentDateTime().addDays(-60);
                for (const QFileInfo& info : QDir(folder).entryInfoList(QDir::Files))
                    if (info.lastModified() < old)
                        QFile::remove(info.filePath());
            }
        }
        QMetaObject::invokeMethod(this, [this, error, path, film] {
            d->downloading = false;
            const bool watched = d->state == QLatin1String("downloading"); // else closed, or searching again
            if (!error.isEmpty())
                return watched ? set("error", error) : App::instance()->toast(error, QStringLiteral("bad"));
            if (watched)
                set("results", found());
            // Another film may have started meanwhile.
            MpvPlayer* player = MpvPlayer::instance();
            if (player->hasMedia() && player->path() == film)
                player->addSubtitle(path); // says itself whether it worked
            else
                App::instance()->toast(tr("The subtitles were for another film, so they were not added."));
        }, Qt::QueuedConnection);
    }).detach();
}

void SubtitleSearch::reset() {
    d->restartSearch();
    d->results.clear();
    set("idle", {});
}
