#include <QCoreApplication>
#include <QDir>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScreen>
#include <QThreadPool>

#include <algorithm>
#include <cmath>

#include "PlayerPrivate.h"
#include "Settings.h"

// Keeping a network stream alive. ffmpeg and curl heal short drops by themselves; this is for
// what they cannot: a hard error, a stream cut short, a connection that goes silent.

using namespace PlayerUtil;

static qint64 nowMs() {
    static const QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }();
    return t.elapsed();
}

void MpvPlayer::Private::bufferingChanged() {
    q->m_recoverAttempt = recovery.active || recovery.landing ? recovery.tries : 0;
    emit q->bufferingChanged();
    if (q->m_gaveUp == recovery.gaveUp) return;
    q->m_gaveUp = recovery.gaveUp;
    emit q->gaveUpChanged();
}

void MpvPlayer::Private::recover(const QString& reason, bool now) {
    if (!hasMedia || !film.stream) return;
    if (now) {
        recovery.tries = 0;
        recovery.gaveUp = false;
    } else if (recovery.active || recovery.gaveUp) {
        return;
    }
    const bool known = recovery.landing || recovery.tries > 0;
    if (recovery.tries >= (film.opened ? 5 : 2)) {
        qCWarning(lcPlayer).noquote() << "giving up:" << reason;
        const QString path = film.path;
        if (!film.opened) {
            broken = {path, recovery.position};
            reset();
            fail(reason);
            return;
        }
        recovery.active = recovery.sent = recovery.landing = false;
        recovery.gaveUp = true;
        landingLimit.stop();
        setPlaying(false);
        setLoading(false);
        bufferingChanged();
        emit q->reloadFinished();
        positionMoved(true);
        fail(tr("The stream from %1 was lost. Press play to try again.").arg(film.remote ? tr("the host") : urlHost(path)));
        return;
    }
    ++recovery.tries;
    if (seeking.active) recovery.position = seeking.target;
    seeking = {};
    exactSeek.stop();
    recovery.active = true;
    recovery.sent = recovery.landing = false;
    landingLimit.stop();
    if (film.loaded && raw.playlistPos >= 0) recovery.index = raw.playlistPos;
    const int wait = now ? 0 : std::min(10 * backoffMs, backoffMs << (recovery.tries - 1));
    qCInfo(lcPlayer).noquote() << "stream: attempt" << recovery.tries << "in" << wait << "ms:" << reason;
    retryTimer.start(wait);
    updateClock();
    bufferingChanged();
    if (!known) emit q->reloadStarted();
}

void MpvPlayer::Private::reloadNow() {
    if (!recovery.active || !hasMedia) return;
    recovery.sent = true;
    recovery.moved = false;
    film.loaded = film.restarted = false;
    raw.eof = false;
    raw.pausedForCache = false;
    log.clear();
    // Live streams rejoin at the live edge; seeking would leave it.
    const bool live = film.opened && recovery.knownDuration <= 0;
    pendingStart = live ? 0 : std::max(0.0, recovery.position);
    if (live) recovery.position = 0;
    ++switching;
    const auto done = [this](int, const QVariant&) { --switching; };
    // The same entry of the list, so the rest of the list stays.
    const QVariantMap entry = raw.playlist.value(recovery.index).toMap();
    if (entry["filename"].toString() == film.path) command({"playlist-play-index", QString::number(recovery.index)}, done);
    else command({"loadfile", film.path, "replace"}, done);
}

void MpvPlayer::Private::finishRecovery() {
    if (!recovery.landing) return;
    recovery.landing = false;
    landingLimit.stop();
    recovery.lastPos = clock.value();
    recovery.lastMove = nowMs();
    updateClock();
    bufferingChanged();
    emit q->reloadFinished();
}

void MpvPlayer::Private::cancelRecovery() {
    retryTimer.stop();
    landingLimit.stop();
    const bool was = recovery.active || recovery.landing;
    const bool lost = recovery.gaveUp;
    recovery = {};
    if (was || lost) bufferingChanged();
    if (was) emit q->reloadFinished();
}

void MpvPlayer::Private::streamMoved(double pos) {
    if (recovery.active || recovery.landing || recovery.gaveUp) return;
    if (recovery.lastPos >= 0 && std::abs(pos - recovery.lastPos) <= 0.05) return;
    const bool first = recovery.lastPos < 0;
    recovery.lastPos = pos;
    recovery.lastMove = nowMs();
    recovery.position = pos;
    // Only real progress earns new attempts, or a dead server would be tried forever.
    if (!first) recovery.tries = 0;
    if (recovery.cutAt >= 0 && pos > recovery.cutAt + 2) recovery.cutAt = -1;
}

void MpvPlayer::Private::watchStream() {
    const qint64 now = nowMs();
    if (!hasMedia || !playing || ended || recovery.active || recovery.gaveUp || waiting.valid) { recovery.lastMove = now; return; }
    // Looking a page up with yt-dlp may take a minute; playing may not stand still that long.
    if (now - recovery.lastMove < (film.loaded ? stallMs : stallMs * 4)) return;
    recovery.lastMove = now;
    if (!film.opened) recovery.position = film.start;
    recover(tr("%1 took too long to answer. Check your connection and try again.").arg(urlHost(film.path)), false);
}

// ---------------------------------------------------------------- yt-dlp

// The hook's script reads its options when mpv starts, and mpv plays nothing before it has.
QList<std::pair<QByteArray, QByteArray>> MpvPlayer::Private::ytDlpOptions() {
    // Media links are opened as they are; without this list yt-dlp would be asked first.
    QStringList media;
    for (const char* e : {"mp4", "mkv", "webm", "avi", "mov", "m4v", "ts", "mp3", "flac", "aac", "ogg", "opus", "wav", "m4a", "m3u8", "mpd"})
        media << QStringLiteral("^[^?#]*%.%1$").arg(QLatin1String(e)) << QStringLiteral("^[^?#]*%.%1[?#]").arg(QLatin1String(e));
    ytDlp = findYtDlp(false);
    // Always a full path: with a bare name Windows would also look into the current folder.
    const QString path = ytDlp.isEmpty() ? QDir::toNativeSeparators(Settings::dataDir() + "/tools/yt-dlp.exe") : ytDlp;
    return {{"ytdl_hook-try_ytdl_first", "yes"}, {"ytdl_hook-exclude", media.join(u'|').toUtf8()}, {"ytdl_hook-ytdl_path", path.toUtf8()}};
}

void MpvPlayer::Private::lookForYtDlp(std::function<void()> then) {
    aside([] { return findYtDlp(true); }, [this, then](const QString& found) {
        if (found.isEmpty() || found == ytDlp) { ytDlp = found; then(); return; }
        ytDlp = found;
        qCInfo(lcPlayer) << "yt-dlp:" << found;
        // The script remembers a search that failed until this option changes. The program may have
        // appeared exactly where it was missing, so the text must differ; an empty last entry does.
        command({"change-list", "script-opts", "append", "ytdl_hook-ytdl_path=" + found + u';'}, [this, then](int, const QVariant&) {
            QTimer::singleShot(80, this, then); // the script hears of it a moment later
        });
    });
}

// This mpv's hook keeps the title of a single video to itself; the answer of yt-dlp is still there.
void MpvPlayer::Private::askPageTitle() {
    get("user-data/mpv/ytdl/json-subprocess-result", [this, no = filmNo](int error, const QVariant& v) {
        const QByteArray json = v.toMap()["stdout"].toString().toUtf8();
        if (error < 0 || json.isEmpty() || no != filmNo) return;
        // It can be megabytes long.
        aside([json] { return QJsonDocument::fromJson(json).object()["title"].toString().simplified().left(300); },
              [this, no](const QString& title) {
                  if (no != filmNo || title.isEmpty() || title == film.title) return;
                  film.title = film.pageTitle = title;
                  emit q->mediaChanged();
              });
    });
}

void MpvPlayer::Private::applyStreamQuality(bool reload) {
    int height = 1080;
    if (!reload) tooMuch = 0;
    if (const auto* s = QGuiApplication::primaryScreen()) height = qRound(s->size().height() * s->devicePixelRatio());
    if (bestCap) height = std::min(height, bestCap);
    set("ytdl-format", ytdlFormat(Settings::instance()->streamQuality(), height));
    if (!reload || !film.page || !film.loaded || recovery.active) return;
    recovery.position = clock.value();
    recover(QStringLiteral("another quality was chosen"), true);
}
