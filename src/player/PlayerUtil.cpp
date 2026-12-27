#include "PlayerUtil.h"
#include "Settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <cmath>

#include <windows.h>
#include <shlwapi.h>
#pragma comment(lib, "shlwapi.lib")

namespace PlayerUtil {

static const QLatin1String kRemote("syncplay-remote://");

static QString tr(const char* text) { return QCoreApplication::translate("Player", text); }

bool isUrl(const QString& path) {
    return path.contains(QLatin1String("://")) && !path.startsWith(QLatin1String("file://"), Qt::CaseInsensitive);
}

bool isRemoteFile(const QString& path) { return path.startsWith(kRemote); }

QString remoteUrl(const QString& id, const QString& name) {
    return kRemote + QString::fromLatin1(QUrl::toPercentEncoding(id)) + u'/' +
           QString::fromLatin1(QUrl::toPercentEncoding(name.section(u'/', -1).section(u'\\', -1)));
}

QString remoteId(const QString& url) {
    return QUrl::fromPercentEncoding(url.mid(kRemote.size()).section(u'/', 0, 0).toLatin1());
}

bool isAllowedUrl(const QString& url) {
    static const QStringList ok{"http", "https", "rtmp", "rtmps", "rtsp", "rtsps", "rtp", "udp",
                                "srt",  "mms",   "mmsh", "ftp",   "ftps", "sftp"};
    return isRemoteFile(url) || ok.contains(url.section(QLatin1String("://"), 0, 0).toLower());
}

bool isDirectMedia(const QString& url) {
    if (isRemoteFile(url)) return true;
    const QString scheme = url.section(QLatin1String("://"), 0, 0).toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) return true;
    QString u = url.toLower();
    if (const auto q = u.indexOf(QRegularExpression(QStringLiteral("[?#]"))); q >= 0) u.truncate(q);
    static const QStringList ext{".mp4", ".mkv",  ".webm", ".avi", ".mov",  ".m4v", ".m3u8", ".mpd", ".ts",
                                 ".mp3", ".flac", ".aac",  ".ogg", ".opus", ".wav", ".m4a"};
    return std::any_of(ext.begin(), ext.end(), [&](const QString& e) { return u.endsWith(e); }) ||
           u.contains(QLatin1String(".m3u8")) || u.contains(QLatin1String(".mpd"));
}

QString urlHost(const QString& url) {
    QString h = QUrl(url).host();
    if (h.startsWith(QLatin1String("www."))) h.remove(0, 4);
    return h.isEmpty() ? url.section(QLatin1String("://"), 1).section(u'/', 0, 0) : h;
}

bool isVideoFile(const QString& name) {
    static const QStringList ext{"mp4", "mkv", "webm", "avi", "mov", "m4v", "ts",  "m2ts", "mts",  "mpg", "mpeg",
                                 "wmv", "flv", "ogv",  "3gp", "vob", "divx", "asf", "mxf",  "rmvb", "rm",  "f4v"};
    return ext.contains(name.section(u'.', -1).toLower()) && name.contains(u'.');
}

QStringList videosInFolder(const QString& dir) {
    QStringList names;
    for (const QString& n : QDir(dir).entryList(QDir::Files | QDir::Readable))
        if (isVideoFile(n)) names << n;
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
        const int c = StrCmpLogicalW(reinterpret_cast<const wchar_t*>(a.utf16()), reinterpret_cast<const wchar_t*>(b.utf16()));
        return c ? c < 0 : a < b;
    });
    QStringList out;
    for (const QString& n : names) out << QDir::toNativeSeparators(QDir(dir).filePath(n));
    return out;
}

QString cleanTitle(const QString& path) {
    if (isRemoteFile(path)) return cleanTitle(QUrl::fromPercentEncoding(path.section(u'/', 3).toLatin1()));
    QString name;
    if (isUrl(path)) {
        const QUrl u(path);
        name = u.fileName();
        // A page link says nothing readable until its real title is known.
        if (name.isEmpty() || !isDirectMedia(path)) return urlHost(path);
        if (name.section(u'.', 0, -2).size() < 3 || name.startsWith(QLatin1String("index."))) return urlHost(path);
    } else {
        name = QFileInfo(path).fileName();
        if (name.isEmpty()) return path;
    }
    if (const auto dot = name.lastIndexOf(u'.'); dot > 0 && name.size() - dot <= 6) name.truncate(dot);
    if (!name.contains(u' ')) name.replace(u'.', u' ').replace(u'_', u' ');
    return name.simplified();
}

QString languageName(const QString& code) {
    if (code.isEmpty() || code == QLatin1String("und") || code == QLatin1String("zxx")) return {};
    const QString base = code.section(u'-', 0, 0).section(u'_', 0, 0).toLower();
    const QLocale::Language l = QLocale::codeToLanguage(base, QLocale::AnyLanguageCode);
    if (l == QLocale::AnyLanguage || l == QLocale::C) return code.toUpper();
    QString name = QLocale::languageToString(l);
    if (const QString region = code.section(u'-', 1).section(u'_', 0); region.size() == 2) {
        const auto t = QLocale::codeToTerritory(region);
        if (t != QLocale::AnyTerritory) name += QStringLiteral(" (%1)").arg(QLocale::territoryToString(t));
    }
    return name;
}

QString codecName(const QString& c) {
    static const QHash<QString, QString> names{
        {"h264", "H.264"},       {"hevc", "HEVC"},       {"av1", "AV1"},       {"vp9", "VP9"},
        {"vp8", "VP8"},          {"mpeg2video", "MPEG-2"}, {"mpeg4", "MPEG-4"}, {"vc1", "VC-1"},
        {"aac", "AAC"},          {"ac3", "Dolby Digital"}, {"eac3", "Dolby Digital Plus"}, {"truehd", "Dolby TrueHD"},
        {"dts", "DTS"},          {"flac", "FLAC"},       {"opus", "Opus"},     {"vorbis", "Vorbis"},
        {"mp3", "MP3"},          {"subrip", "SRT"},      {"ass", "ASS"},       {"webvtt", "WebVTT"},
        {"hdmv_pgs_subtitle", "PGS"}, {"dvd_subtitle", "DVD"}, {"mov_text", "Text"}};
    if (c.startsWith(QLatin1String("pcm_"))) return QStringLiteral("PCM");
    return names.value(c, c.toUpper());
}

QString channelName(int n) {
    switch (n) {
    case 0: return {};
    case 1: return tr("mono");
    case 2: return tr("stereo");
    case 6: return QStringLiteral("5.1");
    case 7: return QStringLiteral("6.1");
    case 8: return QStringLiteral("7.1");
    default: return tr("%1 channels").arg(n);
    }
}

QString trackLabel(const QVariantMap& t, int number) {
    const bool sub = t["type"] == QLatin1String("sub");
    const QString language = languageName(t["lang"].toString());
    QString title = t["title"].toString().simplified();
    if (title.size() > 60) title = title.left(59) + QChar(0x2026);
    QStringList parts;
    if (!language.isEmpty()) parts << language;
    // Titles often repeat what is said anyway: "English", "eng", "Forced".
    const QString low = title.toLower();
    if (!title.isEmpty() && low != language.toLower() && low != t["lang"].toString().toLower() &&
        !(sub && t["forced"].toBool() && low == QLatin1String("forced")))
        parts << title;
    if (parts.isEmpty()) parts << (sub ? tr("Subtitles %1") : tr("Audio %1")).arg(number);
    if (!sub) {
        const QString ch = channelName(t["demux-channel-count"].toInt());
        if (!ch.isEmpty() && !low.contains(ch)) parts << ch;
    }
    if (t["forced"].toBool()) parts << tr("forced");
    if (t["hearing-impaired"].toBool() && !low.contains(QLatin1String("sdh"))) parts << tr("for hard of hearing");
    if (t["visual-impaired"].toBool()) parts << tr("audio description");
    return parts.join(QStringLiteral(", "));
}

QString resolutionName(int w, int h) {
    if (w <= 0 || h <= 0) return {};
    if (h > w) std::swap(w, h); // phone videos
    // Wide films are cropped in height, so either side may name the class.
    static const struct { int w, h; const char* name; } k[]{{7680, 4320, "8K"},   {3840, 2160, "4K"},   {2560, 1440, "1440p"},
                                                            {1920, 1080, "1080p"}, {1280, 720, "720p"}, {854, 480, "480p"}};
    for (const auto& r : k)
        if (w >= r.w * 0.97 || h >= r.h * 0.97) return QString::fromLatin1(r.name);
    return QStringLiteral("%1p").arg(h);
}

QString fpsName(double fps) {
    if (fps <= 0 || fps > 1000) return {};
    return tr("%1 fps").arg(std::abs(fps - std::round(fps)) < 0.07 ? QString::number(qRound(fps)) : QString::number(fps, 'f', 1));
}

QString findYtDlp(bool everywhere) {
    static const QStringList names{"yt-dlp.exe", "yt-dlp_x86.exe", "youtube-dl.exe"};
    const QString exe = QCoreApplication::applicationDirPath();
    const QString roaming = qEnvironmentVariable("APPDATA");
    QStringList dirs{Settings::dataDir() + "/tools", exe + "/tools", exe};
    const bool test = Settings::testMode(); // must not find the owner's copy and go to the internet
    if (!roaming.isEmpty() && !test)
        dirs << roaming + "/SyncPlay2/tools" << roaming + "/SyncPlay2" << roaming + "/SyncPlay/tools" << roaming + "/SyncPlay";
    for (const QString& dir : dirs)
        for (const QString& n : names)
            if (QFileInfo::exists(dir + u'/' + n)) return QDir::toNativeSeparators(dir + u'/' + n);
    // Not SearchPath: it also looks into the current folder, which is the film's folder when a
    // film was double-clicked, and would run whatever lies there.
    if (everywhere && !test)
        for (const QString& dir : qEnvironmentVariable("PATH").split(u';', Qt::SkipEmptyParts))
            for (const QString& n : names)
                if (QDir::isAbsolutePath(dir) && QFileInfo(dir + u'/' + n).isFile()) return QDir::toNativeSeparators(dir + u'/' + n);
    return {};
}

QString ytdlFormat(const QString& quality, int screenHeight) {
    if (quality == QLatin1String("audio")) return QStringLiteral("bestaudio/best");
    int cap = quality.toInt();
    if (cap <= 0) {
        // "Best" is the best this screen can show. More only costs bandwidth, and separate
        // streams far above it stuttered in 1.x.
        cap = 1080;
        for (int step : {1080, 1440, 2160, 4320}) {
            cap = step;
            if (screenHeight <= step * 1.1) break;
        }
    }
    return QStringLiteral("bestvideo[height<=?%1]+bestaudio/best[height<=?%1]/best").arg(cap);
}

Failure explainFailure(const QString& path, bool stream, const QString& mpvError, const QStringList& log) {
    // Without addresses: "/v/14041.mp4" is not the answer 404.
    static const QRegularExpression address(QStringLiteral("[a-z][a-z0-9+.-]*://\\S+"));
    const QString all = log.join(u'\n').remove(path, Qt::CaseInsensitive).toLower().remove(address);
    const auto has = [&](const char* s) { return all.contains(QLatin1String(s)); };
    if (isRemoteFile(path))
        return {tr("The host's film stopped being available. Ask the host to open it again."), false};
    const auto code = [&](const char* c) { return all.contains(QRegularExpression(QStringLiteral("\\b%1\\b").arg(QLatin1String(c)))); };
    if (!stream) {
        const QString name = QFileInfo(path).fileName();
        if (has("no such file") || has("cannot open file") || !QFileInfo::exists(path)) {
            if (!QFileInfo::exists(path))
                return {tr("%1 is not there any more. It may have been moved, renamed or deleted.").arg(name), true};
            return {tr("Windows does not let SyncPlay read %1. Check that you may open it and that no other app locks it.").arg(name), true};
        }
        if (QFileInfo(path).size() == 0) return {tr("%1 is empty. Copy or download it again.").arg(name), true};
        if (mpvError.contains(QLatin1String("no audio or video"))) return {tr("%1 holds no picture or sound to play.").arg(name), true};
        return {tr("SyncPlay cannot play %1. The file may be damaged or not a video.").arg(name), true};
    }
    const QString host = urlHost(path);
    const bool page = !isDirectMedia(path);
    if (page) {
        if (has("private video") || has("is private")) return {tr("This video is private, so it cannot be played."), true};
        if (has("sign in") || has("login") || has("log in") || has("cookies") || has("confirm your age"))
            return {tr("%1 only shows this video to people who are signed in, so SyncPlay cannot open it.").arg(host), true};
        if (has("not available in your country") || has("geo restrict") || has("geo-restrict") || has("blocked it in your country"))
            return {tr("%1 does not offer this video in your country.").arg(host), true};
        if (has("video unavailable") || has("has been removed") || has("no longer available") || code("404"))
            return {tr("This video is not available any more on %1.").arg(host), true};
        if (has("unsupported url") || has("no video") || has("is not a valid url"))
            return {tr("No video was found on this %1 page. Try a link to the video itself.").arg(host), true};
    }
    if (code("404") || has("410 gone")) return {tr("%1 says there is nothing at this address. Check the link.").arg(host), true};
    if (code("401") || code("403")) return {tr("%1 refused to send this video. The link may have expired; get a new one.").arg(host), true};
    if (has("resolve hostname") || has("could not resolve") || has("getaddrinfo") || has("failed to resolve"))
        return {tr("%1 could not be found. Check the address and your internet connection.").arg(host), false};
    if (has("refused") || has("could not connect") || has("couldn't connect") || has("connection failed"))
        return {tr("%1 does not answer. It may be down; try again in a moment.").arg(host), false};
    if (has("timed out") || has("timeout")) return {tr("%1 took too long to answer. Check your connection and try again.").arg(host), false};
    if (has("certificate") || has("ssl") || has("tls")) return {tr("A secure connection to %1 was not possible.").arg(host), false};
    if (page && (has("yt-dlp") || has("youtube-dl") || has("ytdl")))
        return {tr("SyncPlay could not get this video from %1. A newer yt-dlp often helps.").arg(host), false};
    if (mpvError.contains(QLatin1String("unrecognized")) || has("failed to recognize file format"))
        return {tr("This link is not a video SyncPlay can play."), true};
    return {tr("The stream from %1 could not be opened. Check the link and try again.").arg(host), false};
}

QColor livelyColor(const QImage& picture) {
    if (picture.isNull()) return {};
    const QImage im = picture.convertToFormat(QImage::Format_RGB32);
    double r = 0, g = 0, b = 0, weight = 0;
    for (int y = 0; y < im.height(); ++y) {
        const auto* p = reinterpret_cast<const QRgb*>(im.constScanLine(y));
        for (int x = 0; x < im.width(); ++x) {
            const double pr = qRed(p[x]) / 255.0, pg = qGreen(p[x]) / 255.0, pb = qBlue(p[x]) / 255.0;
            const double hi = std::max({pr, pg, pb}), lo = std::min({pr, pg, pb});
            const double sat = hi > 0 ? (hi - lo) / hi : 0;
            const double w = sat * hi + 0.001; // dark pixels have a noisy hue
            r += pr * w; g += pg * w; b += pb * w; weight += w;
        }
    }
    if (weight <= 0) return {};
    const QColor mean = QColor::fromRgbF(float(r / weight), float(g / weight), float(b / weight));
    if (mean.hsvSaturationF() <= 0.06f || mean.valueF() < 0.02f) return {};
    return QColor::fromHsvF(std::max(0.f, mean.hsvHueF()), std::clamp(mean.hsvSaturationF(), 0.45f, 0.80f),
                            std::clamp(mean.valueF(), 0.70f, 0.95f)).toRgb();
}

double shownSpeed(double speed, bool guest) {
    if (!guest) return speed; // nobody corrects it, so it is what was chosen
    static constexpr double steps[]{0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0};
    for (double s : steps)
        if (std::abs(speed / s - 1) <= 0.061) return s; // sync catches up by 6 % at most
    return speed;
}

} // namespace PlayerUtil
