#include "Links.h"

#include <QCollator>
#include <QDirIterator>
#include <QFileInfo>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>

namespace Links {
namespace {
bool hasSuffix(const QString& path, const QSet<QString>& set) { return set.contains(QFileInfo(path).suffix().toLower()); }

bool control(const QString& s) {
    return std::any_of(s.begin(), s.end(), [](QChar c) { return c.category() == QChar::Other_Control; });
}
} // namespace

std::optional<Invite> parseInvite(const QString& text) {
    const QString link = text.trimmed();
    if (link.size() > 4096 || control(link))
        return {};
    const QUrl url(link, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("syncplay") || url.host() != QLatin1String("join") ||
        (!url.path().isEmpty() && url.path() != QLatin1String("/")))
        return {};
    // 1.x writes links with percent escapes only, but reads "+" as a space.
    QString query = url.query(QUrl::FullyEncoded).replace('+', QLatin1String("%20"));
    while (query.endsWith('/'))
        query.chop(1);
    const QUrlQuery q(query);
    const auto value = [&](const char* key) { return q.queryItemValue(QLatin1String(key), QUrl::FullyDecoded); };
    Invite out{value("code").trimmed(), {}, link};
    if (out.code.isEmpty() || out.code.toUtf8().size() > 64 || control(out.code))
        return {};
    if (const QString server = value("url"); !server.isEmpty()) {
        const QUrl s(server, QUrl::StrictMode);
        static const QSet<QString> schemes{"ws", "wss", "http", "https"};
        if (server.toUtf8().size() > 2048 || control(server) || !s.isValid() || !schemes.contains(s.scheme()) ||
            s.host().isEmpty())
            return {};
        // What decides where the connection goes, and nothing a sender could dress up.
        out.where = s.host(QUrl::FullyEncoded);
        if (out.where.contains(':'))
            out.where = '[' + out.where + ']';
        if (s.port() > 0)
            out.where += ':' + QString::number(s.port());
    }
    return out;
}

bool isStreamUrl(const QString& text) {
    static const QSet<QString> schemes{"http", "https", "rtmp", "rtmps", "rtsp", "rtsps", "udp", "rtp", "srt", "mms", "ftp", "ftps", "sftp"};
    const QString t = text.trimmed();
    if (t.size() > 8192 || control(t))
        return false;
    const qsizetype colon = t.indexOf(QLatin1String("://"));
    return colon > 0 && t.size() > colon + 3 && schemes.contains(t.left(colon).toLower());
}

bool isWebLink(const QString& text) {
    const QUrl u(text.trimmed(), QUrl::StrictMode);
    return u.isValid() && text.size() <= 8192 && !control(text) && !u.host().isEmpty() &&
           (u.scheme() == QLatin1String("http") || u.scheme() == QLatin1String("https"));
}

QString withoutSecrets(const QString& url) {
    // By hand: QUrl would also rewrite escapes, and the address must stay what the server gave.
    const qsizetype start = url.indexOf(QLatin1String("://"));
    if (start < 0)
        return url;
    qsizetype end = start + 3;
    while (end < url.size() && url[end] != '/' && url[end] != '?' && url[end] != '#')
        ++end;
    const qsizetype at = url.lastIndexOf('@', end - 1);
    return at < start + 3 ? url : url.left(start + 3) + url.mid(at + 1);
}

bool isMedia(const QString& path) {
    static const QSet<QString> set{"mp4", "mkv", "avi", "mov", "webm", "m4v", "ts", "m2ts", "mts", "mpg", "mpeg", "wmv",
                                   "flv", "ogv", "ogm", "3gp", "vob", "divx", "rmvb", "rm", "asf", "f4v", "mp3", "flac",
                                   "aac", "ogg", "opus", "wav", "m4a", "wma", "mka", "ac3", "dts", "m3u8", "m3u", "mxf"};
    return hasSuffix(path, set);
}

bool isSubtitle(const QString& path) {
    static const QSet<QString> set{"srt", "ass", "ssa", "vtt", "sub", "sup", "smi", "idx", "ttml"};
    return hasSuffix(path, set);
}

bool isImage(const QString& path) {
    static const QSet<QString> set{"png", "jpg", "jpeg", "webp", "gif", "bmp"};
    return hasSuffix(path, set);
}

bool isSafeToOpen(const QString& path) {
    static const QSet<QString> set{"txt", "pdf", "zip", "7z", "rar", "epub", "csv", "log", "md", "tif", "tiff", "heic", "avif", "jfif"};
    return isMedia(path) || isSubtitle(path) || isImage(path) || hasSuffix(path, set);
}

void sortNaturally(QStringList& paths) {
    QCollator order;
    order.setNumericMode(true);
    order.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(paths.begin(), paths.end(), [&](const QString& a, const QString& b) { return order.compare(a, b) < 0; });
}

QStringList mediaIn(const QString& folder) {
    QStringList found;
    const int base = QDir(folder).absolutePath().count('/');
    QDirIterator it(folder, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
    // A whole drive dropped by mistake must not run forever.
    for (int seen = 0; it.hasNext() && seen < 20000 && found.size() < 1000; ++seen) {
        const QString path = it.next();
        if (path.count('/') - base <= 3 && isMedia(path) &&
            !hasSuffix(path, {"m3u", "m3u8"})) // lists of the files beside them
            found << path;
    }
    sortNaturally(found);
    return found;
}

} // namespace Links
