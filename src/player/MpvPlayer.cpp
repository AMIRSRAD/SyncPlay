#include "MpvPlayer.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScreen>
#include <QThreadPool>

#include <algorithm>
#include <clocale>
#include <cmath>
#include <thread>

#include <windows.h>
#include <mpv/client.h>

#include "App.h"
#include "Library.h"
#include "PlayerPrivate.h"
#include "RemoteStream.h"
#include "SeekPreview.h"
#include "Settings.h"

using namespace PlayerUtil;

Q_LOGGING_CATEGORY(lcPlayer, "syncplay.player")

// ---------------------------------------------------------------- FilmClock

void FilmClock::rebase() {
    m_base = value();
    m_since = m_timer.nsecsElapsed();
}

double FilmClock::value() const {
    if (!m_running) return m_base;
    // When mpv falls silent (a stuck stream) time must not run on without the film.
    const qint64 now = std::min(m_timer.nsecsElapsed(), m_heard + 1'500'000'000);
    return m_base + double(std::max<qint64>(0, now - m_since)) / 1e9 * m_rate;
}

void FilmClock::jump(double position) {
    m_base = position;
    m_since = m_heard = m_timer.nsecsElapsed();
    m_fresh = true;
}

void FilmClock::observe(double position) {
    const double error = position - value();
    m_heard = m_timer.nsecsElapsed();
    if (!m_running || m_fresh || std::abs(error) > 0.15) {
        m_base = position;
        m_fresh = false;
    } else {
        m_base = value() + error * 0.12;
    }
    m_since = m_heard;
}

// ---------------------------------------------------------------- mpv plumbing

static QVariant toVariant(const mpv_node& n) {
    switch (n.format) {
    case MPV_FORMAT_STRING: return QString::fromUtf8(n.u.string);
    case MPV_FORMAT_FLAG: return bool(n.u.flag);
    case MPV_FORMAT_INT64: return qlonglong(n.u.int64);
    case MPV_FORMAT_DOUBLE: return n.u.double_;
    case MPV_FORMAT_NODE_ARRAY: {
        QVariantList l;
        for (int i = 0; i < n.u.list->num; ++i) l << toVariant(n.u.list->values[i]);
        return l;
    }
    case MPV_FORMAT_NODE_MAP: {
        QVariantMap m;
        for (int i = 0; i < n.u.list->num; ++i) m.insert(QString::fromUtf8(n.u.list->keys[i]), toVariant(n.u.list->values[i]));
        return m;
    }
    default: return {};
    }
}

static QByteArray text(const QVariant& v) {
    switch (v.typeId()) {
    case QMetaType::Bool: return v.toBool() ? "yes" : "no";
    case QMetaType::Double: return QByteArray::number(v.toDouble(), 'f', 6);
    default: return v.toString().toUtf8();
    }
}

enum Watched : quint64 {
    TimePos = 1, Duration, CoreIdle, PausedForCache, CacheState, EofReached, CacheTime, Playlist, PlaylistPos,
    Tracks, Chapters, Devices, VideoParams, Fps, MediaTitle, OsdSize
};
static constexpr struct { quint64 id; const char* name; } kWatched[]{
    {TimePos, "time-pos"}, {Duration, "duration"}, {CoreIdle, "core-idle"}, {PausedForCache, "paused-for-cache"},
    {CacheState, "cache-buffering-state"}, {EofReached, "eof-reached"}, {CacheTime, "demuxer-cache-time"},
    {Playlist, "playlist"}, {PlaylistPos, "playlist-pos"}, {Tracks, "track-list"}, {Chapters, "chapter-list"},
    {Devices, "audio-device-list"}, {VideoParams, "video-params"}, {Fps, "container-fps"},
    {MediaTitle, "media-title"}, {OsdSize, "osd-dimensions"}};

static qint64 nowMs() {
    static const QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }();
    return t.elapsed();
}

MpvPlayer::Private::Private(MpvPlayer* player, bool withMpv) : q(player) {
    // Always there, also when mpv is not: the window and its items hold on to it.
    surface = std::make_shared<VideoSurface>();
    if (!withMpv) return;
    // Qt sets the system locale; mpv refuses to start with a decimal comma.
    if (std::strcmp(std::setlocale(LC_NUMERIC, nullptr), "C") != 0) std::setlocale(LC_NUMERIC, "C");
    mpv = mpv_create();
    if (!mpv) { qCCritical(lcPlayer) << "mpv did not start"; return; }
    const auto opt = [this](const char* k, const QByteArray& v) {
        if (const int e = mpv_set_option_string(mpv, k, v.constData()); e < 0)
            qCWarning(lcPlayer) << "option" << k << v << mpv_error_string(e), ++refused;
    };
    const QString data = Settings::dataDir();
    for (const char* k : {"config", "terminal", "osc", "input-builtin-bindings", "input-vo-keyboard", "input-media-keys",
                          "load-scripts", "load-stats-overlay", "load-console", "load-osd-console", "load-auto-profiles",
                          "load-select", "load-positioning", "load-commands", "resume-playback", "save-position-on-quit",
                          "media-controls"})
        opt(k, "no");
    opt("idle", "yes");
    opt("vo", "libmpv");
    opt("ytdl", "yes");
    {
        // As a list and not as text: a folder name may contain a comma.
        auto pairs = ytDlpOptions();
        std::vector<char*> keys;
        std::vector<mpv_node> values;
        for (auto& [k, v] : pairs) {
            keys.push_back(k.data());
            values.push_back({.u = {.string = v.data()}, .format = MPV_FORMAT_STRING});
        }
        mpv_node_list list{int(keys.size()), values.data(), keys.data()};
        mpv_node node{.u = {.list = &list}, .format = MPV_FORMAT_NODE_MAP};
        if (mpv_set_option(mpv, "script-opts", MPV_FORMAT_NODE, &node) < 0) ++refused;
    }
    if (Settings::testMode()) opt("ao", "null");
    // A sound card that vanishes must not take the film with it.
    opt("audio-fallback-to-null", "yes");
    opt("audio-client-name", "SyncPlay");
    opt("osd-level", "0");
    // Every end of file stops here, and onEof() decides what follows: a stream that broke off,
    // repeat, the next film. mpv alone cannot tell those apart.
    opt("keep-open", "always");
    opt("keep-open-pause", "no");
    // Frames are due one screen refresh early, the time they need to reach the screen.
    opt("video-timing-offset", "0.012");
    // Follow the sound, not the screen: resampling to the refresh rate shifts the speed by up to
    // 1 %, which the watch-together correction (up to 6 %) would then fight, and it would redraw
    // the window at the full refresh rate.
    opt("video-sync", "audio");
    opt("hr-seek", "default");
    opt("background", "color");
    opt("background-color", "#FF000000");
    // The brightness of an HDR scene is measured on the graphics card. Using last frame's answer
    // spares waiting for this one's: 4 ms per frame on the render thread.
    opt("allow-delayed-peak-detect", "yes");
    opt("volume-max", "130");
    opt("cache", "auto");
    opt("demuxer-max-bytes", "200MiB");
    opt("demuxer-max-back-bytes", "75MiB");
    opt("demuxer-readahead-secs", "20");
    // Without a limit a stalled read blocks for good and even play and pause stop working.
    opt("network-timeout", "30");
    opt("curl-connect-timeout", "15");
    opt("stream-lavf-o", "reconnect=1,reconnect_streamed=1,reconnect_on_network_error=1,reconnect_delay_max=15");
    opt("sub-auto", "fuzzy");
    opt("sub-file-paths", "subs;subtitles;Subs;Subtitles");
    opt("screenshot-format", "png");
    QDir().mkpath(data + "/shader-cache");
    // Compiling shaders costs up to half a second the first time a kind of film is shown.
    opt("gpu-shader-cache-dir", QDir::toNativeSeparators(data + "/shader-cache").toUtf8());
    mpv_request_log_messages(mpv, "warn");
    registerRemoteStream(mpv);
    if (const int e = mpv_initialize(mpv); e < 0) {
        qCCritical(lcPlayer) << "mpv did not start:" << mpv_error_string(e);
        mpv_terminate_destroy(mpv);
        mpv = nullptr;
        return;
    }
    for (const auto& w : kWatched) mpv_observe_property(mpv, w.id, w.name, MPV_FORMAT_NODE);
    mpv_hook_add(mpv, 0, "on_load", 0);

    surface->start(mpv);
    connect(surface.get(), &VideoSurface::readyChanged, this, &Private::onSurfaceReady);
    connect(surface.get(), &VideoSurface::colorSampled, this, &Private::onColor);
    noSurface.setSingleShot(true);
    noSurface.setInterval(4000);
    connect(&noSurface, &QTimer::timeout, this, [this] {
        if (!waiting.valid || surface->ready()) return;
        pictureOff = true;
        set("vid", "no");
        send(std::exchange(waiting, {}).paths);
    });

    // A paused film that gets its picture back sometimes stays black, because mpv lets a redraw
    // overtake the one frame it decoded. Seeking to where it stands brings the frame.
    missingPicture.setSingleShot(true);
    connect(&missingPicture, &QTimer::timeout, this, [this] {
        if (playing || shown || !hasMedia || !film.loaded || !film.hasVideo || seeking.active || !surface->ready() || ++missingTries > 5) return;
        command({"seek", "0", "relative+exact"});
        missingPicture.start(400);
    });

    exactSeek.setSingleShot(true);
    connect(&exactSeek, &QTimer::timeout, this, [this] { if (seeking.active) sendSeek(seeking.target, true); });
    retryTimer.setSingleShot(true);
    connect(&retryTimer, &QTimer::timeout, this, &Private::reloadNow);
    landingLimit.setSingleShot(true);
    connect(&landingLimit, &QTimer::timeout, this, &Private::finishRecovery);
    watchdog.setInterval(500);
    connect(&watchdog, &QTimer::timeout, this, &Private::watchStream);
    saveDelays.setSingleShot(true);
    saveDelays.setInterval(1500);
    connect(&saveDelays, &QTimer::timeout, this, [this] { if (delays.dirty()) aside(delays.writer(), [](bool) {}); });
    second.setInterval(1000);
    connect(&second, &QTimer::timeout, this, &Private::onSecond);

    mpv_set_wakeup_callback(mpv, [](void* p) {
        auto* d = static_cast<Private*>(p);
        if (!d->woken.exchange(true)) QMetaObject::invokeMethod(d, [d] { d->drain(); }, Qt::QueuedConnection);
    }, this);
}

MpvPlayer::Private::~Private() { shutdown(); }

void MpvPlayer::Private::command(const QStringList& args, Reply reply) {
    if (!mpv || closing) return;
    QList<QByteArray> bytes;
    for (const QString& a : args) bytes << a.toUtf8();
    std::vector<const char*> list;
    for (const QByteArray& b : bytes) list.push_back(b.constData());
    list.push_back(nullptr);
    const quint64 id = nextId++;
    if (const int e = mpv_command_async(mpv, id, list.data()); e < 0) {
        qCWarning(lcPlayer) << args.value(0) << mpv_error_string(e);
        if (reply) QMetaObject::invokeMethod(this, [reply, e] { reply(e, {}); }, Qt::QueuedConnection);
        return;
    }
    if (reply) replies.insert(id, std::move(reply));
}

void MpvPlayer::Private::set(const char* name, const QVariant& value) {
    if (!mpv || closing) return;
    const QByteArray v = text(value);
    const char* s = v.constData();
    const quint64 id = nextId++;
    if (const int e = mpv_set_property_async(mpv, id, name, MPV_FORMAT_STRING, &s); e < 0) {
        qCWarning(lcPlayer) << name << v << mpv_error_string(e);
        ++refused;
    } else {
        setNames.insert(id, name + QByteArray("=") + v);
    }
}

void MpvPlayer::Private::get(const char* name, Reply reply) {
    if (!mpv || closing) return;
    const quint64 id = nextId++;
    if (mpv_get_property_async(mpv, id, name, MPV_FORMAT_NODE) >= 0) replies.insert(id, std::move(reply));
}

void MpvPlayer::Private::drain() {
    woken = false;
    while (mpv && !closing) {
        mpv_event* e = mpv_wait_event(mpv, 0);
        if (e->event_id == MPV_EVENT_NONE) break;
        onEvent(e);
    }
    for (const auto& f : std::exchange(afterDrain, {})) f();
}

void MpvPlayer::Private::onEvent(mpv_event* e) {
    switch (e->event_id) {
    case MPV_EVENT_PROPERTY_CHANGE: {
        const auto* p = static_cast<mpv_event_property*>(e->data);
        onProperty(e->reply_userdata, p->format == MPV_FORMAT_NODE ? toVariant(*static_cast<mpv_node*>(p->data)) : QVariant());
        break;
    }
    case MPV_EVENT_COMMAND_REPLY:
        if (auto r = replies.take(e->reply_userdata)) r(e->error, toVariant(static_cast<mpv_event_command*>(e->data)->result));
        break;
    case MPV_EVENT_GET_PROPERTY_REPLY:
        if (auto r = replies.take(e->reply_userdata)) {
            const auto* p = static_cast<mpv_event_property*>(e->data);
            r(e->error, e->error >= 0 && p->format == MPV_FORMAT_NODE ? toVariant(*static_cast<mpv_node*>(p->data)) : QVariant());
        }
        break;
    case MPV_EVENT_SET_PROPERTY_REPLY: {
        const QByteArray what = setNames.take(e->reply_userdata);
        if (e->error < 0) {
            qCWarning(lcPlayer) << "mpv refused" << what << mpv_error_string(e->error);
            ++refused;
        }
        break;
    }
    case MPV_EVENT_LOG_MESSAGE: {
        const auto* m = static_cast<mpv_event_log_message*>(e->data);
        const QString line = QString::fromUtf8(m->text).trimmed();
        qCInfo(lcPlayer).noquote() << QLatin1String(m->prefix) << line;
        log << QLatin1String(m->prefix) + QStringLiteral(": ") + line;
        if (log.size() > 30) log.removeFirst();
        break;
    }
    case MPV_EVENT_HOOK: onLoadHook(static_cast<mpv_event_hook*>(e->data)->id); break;
    case MPV_EVENT_FILE_LOADED: if (!switching) onFileLoaded(); break;
    case MPV_EVENT_SEEK: if (seeking.sent == 0) seeking.seen = true; break;
    case MPV_EVENT_PLAYBACK_RESTART: if (!switching) onRestart(); break;
    case MPV_EVENT_END_FILE:
        // afterDrain: mpv hands out its log last, and the log says what went wrong.
        if (!switching)
            get("playlist", [this, no = filmNo, end = *static_cast<mpv_event_end_file*>(e->data)](int, const QVariant& list) {
                afterDrain << [this, no, end, list] { if (no == filmNo && !switching) onEndFile(&end, list.toList()); };
            });
        break;
    case MPV_EVENT_QUEUE_OVERFLOW: qCWarning(lcPlayer) << "mpv events were lost"; break;
    default: break;
    }
}

void MpvPlayer::Private::onProperty(quint64 id, const QVariant& v) {
    switch (id) {
    case TimePos:
        if (!v.isValid() || switching) break;
        raw.timePos = v.toDouble();
        if (!film.loaded || seeking.active) break;
        if (film.stream) streamMoved(raw.timePos);
        if (recovery.active || recovery.landing || ended) break;
        clock.observe(raw.timePos);
        positionMoved(false);
        break;
    case Duration:
        if (!film.loaded || switching) break;
        if (v.toDouble() > 0) recovery.knownDuration = v.toDouble();
        if (std::abs(film.duration - v.toDouble()) > 0.0005) { film.duration = v.toDouble(); emit q->durationChanged(); }
        break;
    case CoreIdle:
        raw.coreIdle = !v.isValid() || v.toBool();
        updateClock();
        break;
    case PausedForCache:
        raw.pausedForCache = v.toBool();
        updateClock();
        bufferingChanged();
        break;
    case CacheState:
        raw.cachePercent = v.isValid() ? v.toInt() : 100;
        if (raw.pausedForCache) bufferingChanged();
        break;
    case EofReached:
        raw.eof = v.toBool();
        if (raw.eof && !switching && film.loaded) onEof();
        break;
    case CacheTime: {
        const double t = v.toDouble();
        // Slow is not dead: while data still comes in there is nothing to repair.
        if (film.stream && t > raw.cacheTime) recovery.lastMove = nowMs();
        if (film.stream && std::abs(t - raw.cacheTime) >= 0.4) { raw.cacheTime = t; emit q->bufferedChanged(); }
        break;
    }
    case Playlist: raw.playlist = v.toList(); emit q->playlistChanged(); break;
    case PlaylistPos: raw.playlistPos = v.isValid() ? v.toInt() : -1; emit q->playlistChanged(); break;
    case Tracks: raw.tracks = v.toList(); if (film.loaded && !switching) updateTracks(); break;
    case Chapters: raw.chapters = v.toList(); if (film.loaded && !switching) emit q->chaptersChanged(); break;
    case Devices: raw.devices = v.toList(); applyAudioDevice(); emit q->audioDevicesChanged(); break;
    case VideoParams: raw.video = v.toMap(); if (film.loaded && !switching) updateVideoInfo(); break;
    case Fps: raw.fps = v.toDouble(); if (film.loaded && !switching) updateVideoInfo(); break;
    case MediaTitle: {
        const QString t = v.toString();
        // Without a title of its own mpv repeats the file name or link.
        if (switching || !film.loaded || t.isEmpty() || film.remote) break;
        const bool own = !film.path.endsWith(t) && t != film.path;
        const QString title = !film.pageTitle.isEmpty() ? film.pageTitle : own ? t.simplified() : cleanTitle(film.path);
        if (title != film.title) { film.title = title; emit q->mediaChanged(); }
        break;
    }
    case OsdSize: {
        const QVariantMap m = v.toMap();
        const int l = std::max(0, m["ml"].toInt()), t = std::max(0, m["mt"].toInt());
        const int w = m["w"].toInt() - l - std::max(0, m["mr"].toInt()), h = m["h"].toInt() - t - std::max(0, m["mb"].toInt());
        surface->setFilmRect(w > 0 && h > 0 ? QRect(l, t, w, h) : QRect());
        break;
    }
    }
}

void MpvPlayer::Private::shutdown() {
    if (closing || !mpv) return;
    closing = true;
    for (QTimer* t : {&noSurface, &missingPicture, &exactSeek, &retryTimer, &watchdog, &landingLimit, &second, &duckTimer, &saveDelays}) t->stop();
    if (delays.dirty()) delays.writer()(); // a small local file
    playing = false;
    updateAwake();
    preview.reset();
    replies.clear();
    mpv_set_wakeup_callback(mpv, nullptr, nullptr);
    cancelRemoteStreams();
    // Normally the window freed the render context long ago; mpv must not end before it.
    surface->shutdown();
    // Closing a stuck network source can take long, and the process is ending anyway.
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread([mpv = this->mpv, done] { mpv_terminate_destroy(mpv); *done = true; }).detach();
    for (int i = 0; i < 300 && !*done; ++i) Sleep(10);
    if (!*done) qCWarning(lcPlayer) << "mpv did not close in time";
    mpv = nullptr;
}

// ---------------------------------------------------------------- Opening

void MpvPlayer::Private::open(const QStringList& paths, bool append, double start) {
    if (!mpv) { fail(tr("The player could not start. Install SyncPlay again.")); return; }
    QStringList list;
    for (QString p : paths) {
        p = p.trimmed();
        if (p.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) p = QUrl(p).toLocalFile();
        if (p.isEmpty()) continue;
        if (!isUrl(p)) p = QDir::toNativeSeparators(p);
        else if (!isAllowedUrl(p)) { fail(tr("SyncPlay cannot open this kind of link. Use a web address or a file.")); continue; }
        list << p;
    }
    if (list.isEmpty()) return;
    ++openNo;
    // A folder is its films. A dead network drive can hold the question up for long, so it is
    // asked elsewhere, and only for paths that do not look like a file.
    if (list.size() == 1 && !isUrl(list[0]) && QFileInfo(list[0]).suffix().isEmpty()) {
        const QString dir = list[0];
        aside([dir] { return QFileInfo(dir).isDir() ? videosInFolder(dir) : QStringList{dir}; },
              [this, dir, append, start, no = openNo](const QStringList& files) {
                  if (!append && no != openNo) return;
                  if (files.isEmpty()) fail(tr("There are no videos in %1.").arg(QFileInfo(dir).fileName()));
                  else load({files, append, start, true});
              });
        return;
    }
    load({list, append, start, true});
}

void MpvPlayer::Private::load(const Open& o) {
    if (o.append && waiting.valid) { waiting.paths += o.paths; return; }
    if (o.append && (hasMedia || !raw.playlist.isEmpty())) {
        const int first = int(raw.playlist.size());
        folderMode = false;
        for (const QString& p : o.paths) command({"loadfile", p, "append"});
        // The list is there but nothing plays: start with the first of the new ones.
        if (!hasMedia) playIndex(first);
        return;
    }
    cancelRecovery();
    raw.fps = 0;
    if (aspect != QLatin1String("auto") || zoom != 1 || rotation) {
        aspect = QStringLiteral("auto"); zoom = 1; rotation = 0;
        applyView();
        emit q->viewChanged();
    }
    folderMode = o.paths.size() == 1;
    beginFilm(o.paths[0], o.start);
    fresh = true;
    setPlaying(true);
    // mpv cannot start a video before the window can draw it. If no window comes (started
    // minimised), the sound starts alone and the picture joins later.
    if (!surface->ready() && !pictureOff) {
        waiting = o;
        noSurface.start();
    } else {
        waiting = {};
        send(o.paths);
    }
}

void MpvPlayer::Private::send(const QStringList& paths) {
    ++switching;
    // Installed a minute ago, or only in PATH? Worth a look before saying that it is missing.
    if (film.page && ytDlp.isEmpty()) {
        lookForYtDlp([this, paths, no = filmNo] {
            --switching;
            if (no != filmNo || !hasMedia) return;
            if (!ytDlp.isEmpty()) { send(paths); return; }
            ++switching;
            sendNow(paths);
        });
        return;
    }
    sendNow(paths);
}

void MpvPlayer::Private::sendNow(const QStringList& paths) {
    command({"loadfile", paths[0], "replace"}, [this](int, const QVariant&) { --switching; });
    for (qsizetype i = 1; i < paths.size(); ++i) command({"loadfile", paths[i], "append"});
}

void MpvPlayer::Private::beginFilm(const QString& path, double start) {
    ++filmNo;
    exactSeek.stop();
    seeking = {};
    film = {};
    film.path = path;
    film.remote = isRemoteFile(path);
    film.stream = isUrl(path);
    film.page = film.stream && !isDirectMedia(path);
    film.title = cleanTitle(path);
    film.start = std::max(0.0, start);
    pendingStart = start;
    raw.eof = false;
    raw.cacheTime = 0;
    raw.pausedForCache = false;
    log.clear();
    folderNext.clear();
    applyDelays(film.remote ? FilmDelays::Pair() : delays.of(path));
    tooMuch = 0;
    drawnAtOpen = surface->drawn();
    if (color.isValid()) { color = {}; emit q->pictureColorChanged(); }
    clock.setRunning(false);
    clock.jump(film.start);
    hasMedia = true;
    surface->setMediaOpen(true);
    if (raw.loopA >= 0 || raw.loopB >= 0) q->clearLoop();
    setEnded(false);
    setLoading(true);
    updatePictureShown();
    emit q->mediaChanged();
    emit q->durationChanged();
    emit q->bufferedChanged();
    bufferingChanged();
    emit q->videoInfoChanged();
    emit q->tracksChanged();
    emit q->chaptersChanged();
    positionMoved(true);
    if (preview) preview->close();
}

// mpv is about to open an entry of its playlist and waits here for the starting position.
void MpvPlayer::Private::onLoadHook(quint64 hook) {
    // afterDrain: behind the end of the film before, see MPV_EVENT_END_FILE.
    get("path", [this, hook](int error, const QVariant& v) { afterDrain << [this, hook, error, v] {
        const QString path = v.toString();
        if (error >= 0 && !switching && !path.isEmpty()) {
            if (path != film.path || (!film.loading && !recovery.active) || !hasMedia) {
                cancelRecovery();
                beginFilm(path, -1); // the playlist moved on
            }
            double start = pendingStart;
            if (start < 0 && !recovery.active && Settings::instance()->resumePlayback() && !film.remote) {
                start = Library::instance()->resumePosition(path);
                film.resumed = start > 5;
            }
            if (pendingStart >= 0) seeking = {}; // a seek made while opening is this start
            pendingStart = -1;
            if (start < 0.5) start = 0;
            film.start = start;
            // mpv keeps "track 2" for every file after this one. Fine for the next episode, but in
            // another film number 2 is something else.
            if (std::exchange(fresh, false)) { set("aid", QStringLiteral("auto")); set("sid", QStringLiteral("auto")); }
            if (!recovery.active) clock.jump(start);
            set("file-local-options/start", start > 0 ? QVariant(start) : QVariant(QStringLiteral("none")));
            if (film.remote) set("file-local-options/force-media-title", film.title);
            const QString host = QUrl(path).host();
            if (host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1") || host == QLatin1String("::1"))
                set("file-local-options/http-proxy", QString());
        }
        if (mpv && !closing) mpv_hook_continue(mpv, hook);
    }; });
}

void MpvPlayer::Private::onFileLoaded() {
    // The change events may still be behind, so ask once for everything a new film needs.
    static const char* const names[]{"duration", "media-title", "track-list", "chapter-list", "video-params",
                                     "container-fps", "playlist", "playlist-pos"};
    auto all = std::make_shared<QVariantMap>();
    for (const char* n : names)
        get(n, [this, n, all, no = filmNo](int, const QVariant& v) {
            all->insert(QLatin1String(n), v);
            if (n == names[std::size(names) - 1] && no == filmNo && !switching) finishLoading(*all);
        });
}

void MpvPlayer::Private::finishLoading(const QVariantMap& p) {
    film.loaded = true;
    if (recovery.active) // the reload has only the film's own tracks
        for (const Film::Added& a : std::as_const(film.added))
            command({a.audio ? "audio-add" : "sub-add", a.path, a.on ? "select" : "auto"});
    film.duration = std::max(0.0, p["duration"].toDouble());
    recovery.knownDuration = film.duration;
    raw.tracks = p["track-list"].toList();
    raw.chapters = p["chapter-list"].toList();
    raw.video = p["video-params"].toMap();
    raw.fps = p["container-fps"].toDouble();
    raw.playlist = p["playlist"].toList();
    raw.playlistPos = p["playlist-pos"].isValid() ? p["playlist-pos"].toInt() : -1;
    film.opened = true;
    onProperty(MediaTitle, p["media-title"]);
    updateTracks();
    updateVideoInfo();
    emit q->mediaChanged();
    emit q->durationChanged();
    emit q->chaptersChanged();
    emit q->playlistChanged();
    findFolderNext();
    applyQuality();
    const bool again = recovery.active;
    if (again) {
        recovery.active = recovery.sent = false;
        recovery.landing = true;
        landingLimit.start(10000);
        bufferingChanged();
    } else {
        applySubtitles();
        if (film.resumed) App::instance()->toast(tr("Resumed from %1").arg(App::formatTime(film.start)));
        broken = {};
        if (film.page) askPageTitle();
        emit q->fileLoaded();
    }
    recovery.lastMove = nowMs();
    if (seeking.active) sendSeek(seeking.target, true); // asked for while it was opening
    if (film.restarted) onRestart();
    updateClock();
    if (raw.eof) onEof();
}

void MpvPlayer::Private::onRestart() {
    film.restarted = true;
    if (!film.loaded) return; // finishLoading comes back here
    if (seeking.active) {
        // Only the restart that follows mpv's start on our last seek is the landing.
        if (seeking.sent == 0 && seeking.seen && !seeking.quick) landed();
        else if (film.loading) { setLoading(false); updatePictureShown(); }
        return;
    }
    get("time-pos", [this, no = filmNo](int error, const QVariant& v) {
        if (no != filmNo || seeking.active || switching) return;
        const double pos = error >= 0 ? v.toDouble() : film.start;
        raw.timePos = pos;
        const bool elsewhere = std::exchange(recovery.moved, false) && film.duration > 0 && std::abs(pos - recovery.position) > 1;
        if (recovery.landing && (elsewhere || (recovery.position > 1 && pos < recovery.position * 0.5))) {
            // The reloaded stream begins at 0:00, or somebody chose another place while it was
            // opening. Nobody may be told that before the way there.
            seeking.target = recovery.position;
            seeking.active = true;
            sendSeek(recovery.position, true);
            return;
        }
        clock.jump(pos);
        setLoading(false);
        updatePictureShown();
        if (recovery.landing) finishRecovery();
        updateClock();
        positionMoved(true);
        updateAwake();
        emit q->seekLanded();
    });
}

void MpvPlayer::Private::onEndFile(const mpv_event_end_file* e, const QVariantList& list) {
    if (e->reason != MPV_END_FILE_REASON_ERROR && !(e->reason == MPV_END_FILE_REASON_EOF && !film.loaded)) return;
    if (!hasMedia) return;
    const QString why = QString::fromUtf8(mpv_error_string(e->error));
    const double at = film.loaded ? (recovery.landing || recovery.active ? recovery.position : clock.value()) : film.start;
    qCWarning(lcPlayer) << "could not play" << film.path << why;
    qsizetype index = 0;
    while (index < list.size() && list[index].toMap()["id"].toLongLong() != e->playlist_entry_id) ++index;
    const bool last = index + 1 >= list.size();
    raw.playlist = list;
    if (index < list.size()) recovery.index = int(index);
    film.loaded = film.restarted = false;
    updateClock();
    const QString path = film.path;
    if (film.stream) {
        const Failure f = explainFailure(path, true, why, log);
        const bool needsYtDlp = film.page && ytDlp.isEmpty();
        if (!needsYtDlp && (film.opened || !f.permanent)) {
            recovery.active = false; // this attempt is over
            recovery.position = at;
            recover(f.message, false);
            // Otherwise mpv goes on with the next of the list while this one is only interrupted.
            if (hasMedia && !last) command({"stop", "keep-playlist"});
            return;
        }
        broken = {path, at};
        if (last) reset();
        fail(needsYtDlp ? tr("Install yt-dlp to play %1 links: put yt-dlp.exe into %2.")
                              .arg(urlHost(path), QDir::toNativeSeparators(Settings::dataDir() + "/tools"))
                        : f.message);
        return;
    }
    broken = {path, at};
    // Looking at the file may block on a dead drive.
    aside([path, why, lines = log] { return explainFailure(path, false, why, lines); }, [this](const Failure& f) { fail(f.message); });
    if (last) reset();
}

void MpvPlayer::Private::reset() {
    const auto keep = broken;
    cancelRecovery();
    ++filmNo;
    exactSeek.stop();
    seeking = {};
    film = {};
    hasMedia = playing = backIn = false;
    broken = keep;
    folderNext.clear();
    raw.cacheTime = 0;
    raw.pausedForCache = false;
    clock.setRunning(false);
    clock.jump(0);
    applyDelays({});
    if (raw.loopA >= 0 || raw.loopB >= 0) q->clearLoop();
    setEnded(false);
    setLoading(false);
    updatePictureShown();
    surface->setMediaOpen(false);
    second.stop();
    if (preview) preview->close();
    updateAwake();
    emit q->mediaChanged();
    emit q->playingChanged();
    emit q->durationChanged();
    emit q->bufferedChanged();
    bufferingChanged();
    emit q->videoInfoChanged();
    emit q->tracksChanged();
    emit q->chaptersChanged();
    emit q->playlistChanged();
    positionMoved(true);
}

void MpvPlayer::Private::fail(const QString& message) {
    qCWarning(lcPlayer).noquote() << message;
    emit q->failed(message);
}

void MpvPlayer::Private::onSurfaceReady(bool ready) {
    if (ready) {
        noSurface.stop();
        if (waiting.valid) send(std::exchange(waiting, {}).paths);
        if (pictureOff) { // the window came back, or a new graphics device after a driver reset
            pictureOff = false;
            set("vid", videoTrack > 0 ? QVariant(videoTrack) : QVariant(QStringLiteral("auto")));
            missingTries = 0;
            missingPicture.start(400);
        }
        applyQuality();
    } else {
        // Losing the render context switched mpv's video track off. The sound goes on.
        pictureOff = true;
        drawnAtOpen = surface->drawn();
        updatePictureShown();
    }
}

// ---------------------------------------------------------------- State

void MpvPlayer::Private::setPlaying(bool on) {
    set("pause", !on);
    const bool changed = playing != on;
    playing = on;
    backIn = false;
    recovery.lastMove = nowMs();
    updateClock();
    updateAwake();
    if (hasMedia && (playing || statsOn)) second.start(); else second.stop();
    if (changed) { emit q->playingChanged(); positionMoved(true); }
}

void MpvPlayer::Private::setLoading(bool on) {
    if (film.loading == on) return;
    film.loading = on;
    emit q->loadingChanged();
}

void MpvPlayer::Private::setEnded(bool on) {
    if (ended == on) return;
    ended = on;
    emit q->endedChanged();
}

void MpvPlayer::Private::updateClock() {
    clock.setRunning(playing && film.loaded && film.restarted && !raw.coreIdle && !seeking.active &&
                     !recovery.active && !recovery.landing && !ended);
    const bool watch = film.stream && hasMedia && playing && !ended && !recovery.gaveUp;
    if (watch != watchdog.isActive()) { if (watch) watchdog.start(); else watchdog.stop(); }
}

void MpvPlayer::Private::positionMoved(bool now) {
    const qint64 t = nowMs();
    if (!now && t - lastPositionSignal < 95) return;
    lastPositionSignal = t;
    emit q->positionChanged();
}

// Windows must not dim the screen in the middle of a film, but may when it is paused.
void MpvPlayer::Private::updateAwake() {
    const bool on = hasMedia && playing && !ended && !closing;
    if (on == awake && !on) return;
    awake = on;
    SetThreadExecutionState(!on ? ES_CONTINUOUS
                            : film.moving ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED
                                          : ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
}

void MpvPlayer::Private::updatePictureShown() {
    const bool on = hasMedia && film.loaded && film.restarted && film.hasVideo && surface->ready() && surface->drawn() > drawnAtOpen;
    if (on == shown) return;
    shown = q->m_pictureShown = on;
    emit q->pictureShownChanged();
}

void MpvPlayer::Private::updateTracks() {
    for (Film::Added& a : film.added) // while a stream reloads they are missing, and the last answer counts
        for (const QVariant& v : std::as_const(raw.tracks))
            if (const QVariantMap t = v.toMap(); t["external-filename"].toString() == a.path) a.on = t["selected"].toBool();
    bool video = false, moving = false;
    for (const QVariant& v : raw.tracks) {
        const QVariantMap t = v.toMap();
        if (t["type"] != QLatin1String("video")) continue;
        if (t["selected"].toBool()) { videoTrack = t["id"].toInt(); }
        if (t["selected"].toBool() || pictureOff) {
            video = true;
            moving = moving || !(t["albumart"].toBool() || t["image"].toBool());
        }
    }
    if (video != film.hasVideo || moving != film.moving) {
        film.hasVideo = video;
        film.moving = moving;
        updateVideoInfo();
        updatePictureShown();
        updateAwake();
    }
    emit q->tracksChanged();
}

void MpvPlayer::Private::updateVideoInfo() {
    const QVariantMap& p = raw.video;
    const int w = p["w"].toInt(), h = p["h"].toInt();
    QSize size(p.value("dw", w).toInt(), p.value("dh", h).toInt());
    if (p["rotate"].toInt() % 180) size.transpose();
    QStringList parts;
    if (film.moving && w > 0) {
        const QString gamma = p["gamma"].toString();
        const bool hdr = gamma == QLatin1String("pq") || gamma == QLatin1String("hlg");
        parts << resolutionName(w, h) + (hdr ? QStringLiteral(" HDR") : QString());
        for (const QVariant& v : raw.tracks)
            if (const QVariantMap t = v.toMap(); t["type"] == QLatin1String("video") && t["selected"].toBool())
                parts << codecName(t["codec"].toString());
        if (const QString f = fpsName(raw.fps); !f.isEmpty()) parts << f;
    }
    const QString info = parts.join(QStringLiteral(", "));
    const bool sized = size != film.size || film.fps != raw.fps;
    film.size = size;
    film.info = info;
    film.fps = raw.fps;
    if (sized) applyQuality();
    emit q->videoInfoChanged();
}

// ---------------------------------------------------------------- Seeking

void MpvPlayer::Private::seek(double time, bool quick) {
    if (!hasMedia || !std::isfinite(time)) return;
    time = std::max(0.0, time);
    if (film.duration > 0) time = std::min(time, film.duration);
    if (recovery.active || recovery.landing || recovery.gaveUp) {
        // The stream is on its way back: come back there instead.
        recovery.position = time;
        recovery.moved = true;
        if (recovery.sent) pendingStart = time;
        positionMoved(true);
        return;
    }
    const qint64 now = nowMs();
    const bool burst = seeking.active && now - seeking.at < 350;
    seeking.active = true;
    seeking.target = time;
    seeking.at = now;
    recovery.lastMove = now;
    if (ended) {
        setEnded(false);
        backIn = !q->m_guest; // guests follow their host
    }
    if (!quick && backIn) setPlaying(true);
    clock.jump(time);
    updateClock();
    if (!film.loaded) { pendingStart = time; film.start = time; positionMoved(true); return; }
    if (quick || burst) {
        // Many seeks in a row (a held key, a dragged bar): key frames are quick to show. The
        // exact place follows when the hand rests.
        sendSeek(time, false);
        exactSeek.start(quick ? 1200 : 160);
    } else {
        sendSeek(time, true);
    }
    positionMoved(true);
}

void MpvPlayer::Private::sendSeek(double time, bool exact) {
    exactSeek.stop();
    seeking.seen = false;
    seeking.quick = !exact;
    ++seeking.sent;
    command({"seek", QString::number(time, 'f', 6), exact ? "absolute+exact" : "absolute+keyframes"},
            [this, no = filmNo](int error, const QVariant&) {
                if (no != filmNo) return;
                --seeking.sent;
                if (error < 0 && seeking.sent == 0) { landed(); return; } // not seekable: say where we are
                // Some streams take the command and only write to the log that they cannot do it.
                QTimer::singleShot(1500, this, [this, no, at = seeking.at] {
                    if (no == filmNo && film.loaded && seeking.active && seeking.at == at && !seeking.sent && !seeking.seen && !seeking.quick) landed();
                });
            });
}

void MpvPlayer::Private::landed() {
    get("time-pos", [this, no = filmNo, at = seeking.at](int error, const QVariant& v) {
        if (no != filmNo || !seeking.active || seeking.sent || seeking.at != at) return;
        const double pos = error >= 0 ? v.toDouble() : seeking.target;
        seeking.active = false;
        raw.timePos = pos;
        clock.jump(pos);
        setLoading(false);
        updatePictureShown();
        if (recovery.landing) finishRecovery();
        updateClock();
        positionMoved(true);
        emit q->seekLanded();
        get("eof-reached", [this, no](int, const QVariant& e) { if (no == filmNo && !seeking.active && e.toBool()) { raw.eof = true; onEof(); } });
    });
}

// ---------------------------------------------------------------- The end of a file

void MpvPlayer::Private::onEof() {
    if (!hasMedia || !film.loaded || ended || seeking.active || recovery.active) return;
    if (!playing) return; // paused on the last frame; play() comes back here
    const double pos = std::max(raw.timePos, clock.value());
    const double total = std::max(film.duration, recovery.knownDuration);
    if (film.stream) {
        const bool early = total > 0 && pos < total - 2;
        // The same place twice means the stream really ends there and its length was a guess.
        const bool again = recovery.cutAt >= 0 && std::abs(pos - recovery.cutAt) < 2;
        if (total <= 0 || (early && !again)) {
            recovery.cutAt = pos;
            recovery.position = total <= 0 ? 0 : pos;
            recover(tr("The stream broke off."), false);
            return;
        }
    }
    // mpv calls it the end as well when a file cannot be read any further.
    if (!film.stream && film.moving && total > 0 && pos < total - 5 && !film.endKnown) {
        if (std::exchange(film.endAsked, true)) return;
        aside([path = film.path] { return QFileInfo::exists(path); }, [this, no = filmNo, pos, total](bool there) {
            if (no != filmNo) return;
            film.endAsked = false;
            // Some files only claim a wrong length; a few per cent are not worth a word.
            if (!there || pos < total - std::max(30.0, total * .05)) { brokeOff(pos, there); return; }
            film.endKnown = true;
            onEof();
        });
        return;
    }
    const QString repeat = this->repeat();
    const int count = int(raw.playlist.size());
    if (repeat == QLatin1String("one") || (repeat == QLatin1String("all") && count <= 1)) {
        seek(0, false);
        return;
    }
    if (raw.playlistPos + 1 < count) { playIndex(raw.playlistPos + 1); return; }
    if (repeat == QLatin1String("all")) { playIndex(0); return; }
    if (mayUseFolder() && Settings::instance()->autoNextInFolder() && playFolderNext()) return;
    if (film.duration > 0) clock.jump(film.duration);
    setEnded(true);
    setPlaying(false);
    positionMoved(true);
}

// Not the end: the place is kept, and nothing else starts by itself.
void MpvPlayer::Private::brokeOff(double at, bool there) {
    if (!playing || ended || seeking.active) return;
    setPlaying(false);
    clock.jump(at);
    positionMoved(true);
    const QString name = QFileInfo(film.path).fileName();
    fail(there ? tr("%1 stops here, before its end. The file is not complete; copy or download it again.").arg(name)
               : tr("%1 cannot be read any more. Is its drive still connected? Your place is kept.").arg(name));
}

bool MpvPlayer::Private::mayUseFolder() const { return folderMode && !q->m_roomActive && !film.stream; }

void MpvPlayer::Private::findFolderNext() {
    folderNext.clear();
    if (!folderMode || film.stream || raw.playlistPos + 1 < raw.playlist.size()) return;
    aside([path = film.path] {
        const QStringList files = videosInFolder(QFileInfo(path).path());
        const qsizetype i = files.indexOf(path, 0, Qt::CaseInsensitive);
        return i >= 0 && i + 1 < files.size() ? files[i + 1] : QString();
    }, [this, no = filmNo](const QString& next) {
        if (no != filmNo || next.isEmpty()) return;
        folderNext = next;
        emit q->playlistChanged();
    });
}

bool MpvPlayer::Private::playFolderNext() {
    if (folderNext.isEmpty()) return false;
    command({"loadfile", folderNext, "append"});
    playIndex(int(raw.playlist.size()));
    return true;
}

void MpvPlayer::Private::playIndex(int index) {
    cancelRecovery();
    if (ended || !playing) { setEnded(false); setPlaying(true); }
    seeking = {};
    exactSeek.stop();
    // Events up to the answer still belong to the film that is left.
    ++switching;
    film.loading = false; // so that the same path counts as a new start
    command({"playlist-play-index", QString::number(index)}, [this](int, const QVariant&) { --switching; });
}

// ---------------------------------------------------------------- Public face

// Whoever deletes the player, or nobody: instance() is always a living object. After the end it is
// one without mpv, which opens nothing and answers every question with "no film", because others
// may still ask while the program closes.
static MpvPlayer* g_player = nullptr;
static bool g_playerEnded = false;

MpvPlayer::MpvPlayer(QObject* parent) : QObject(parent), d(new Private(this, !g_playerEnded)) {
    if (!d->mpv) return;
    d->bindSettings();
    connect(this, &MpvPlayer::clearRequested, d.get(), &Private::clearList);
    // An update may lie somewhere else than the copy that came with the app.
    connect(App::instance(), &App::ytDlpChanged, d.get(), [this] { if (App::instance()->ytDlpState() == QLatin1String("done")) d->lookForYtDlp([] {}); });
    connect(this, &MpvPlayer::scrubRequested, d.get(), [this](double t) { d->seek(t, true); });
    // The window (and with it the render context) goes before the application object, so this is
    // the moment when mpv may end.
    qAddPostRoutine([] { if (g_player) g_player->d->shutdown(); });
}

MpvPlayer::~MpvPlayer() {
    d->shutdown();
    if (g_player != this) return;
    g_player = nullptr;
    g_playerEnded = true;
}

void MpvPlayer::requestPreview(double time) {
    auto& f = d->film;
    if (!Settings::instance()->seekPreviews() || !d->hasMedia || !f.loaded || !f.moving || f.duration <= 0) return;
    // A second connection only where the first has plenty to spare, and never over a room: the
    // host's upload is needed for the film itself.
    if (f.remote || f.page || d->recovering()) return;
    if (f.stream && (f.path.contains(QLatin1String(".m3u8")) || f.path.contains(QLatin1String(".mpd")) || d->raw.pausedForCache ||
                     (d->raw.cacheTime - d->clock.value() < 10 && d->raw.cacheTime < f.duration - 3))) return;
    if (!d->preview) {
        d->preview = std::make_unique<SeekPreview>(QDir::toNativeSeparators(Settings::dataDir() + "/shader-cache"));
        connect(d->preview.get(), &SeekPreview::ready, this, &MpvPlayer::previewReady);
    }
    if (!d->preview->isOpen()) d->preview->open(f.path, f.duration, f.size, f.stream, f.stream ? d->proxy : QString());
    d->preview->request(time);
}

MpvPlayer* MpvPlayer::instance() {
    if (!g_player) g_player = new MpvPlayer;
    return g_player;
}

MpvPlayer* MpvPlayer::create(QQmlEngine* engine, QJSEngine*) {
    auto* s = instance();
    QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership);
    addPreviewProvider(engine);
    return s;
}

bool MpvPlayer::loadFile(const std::string& path) { open(QString::fromStdString(path)); return true; }

void MpvPlayer::play() {
    if (!d->hasMedia) return;
    if (d->recovery.gaveUp) { d->setPlaying(true); d->recover({}, true); return; }
    if (d->ended) {
        d->setEnded(false);
        d->setPlaying(true);
        d->seek(0, false);
        return;
    }
    d->setPlaying(true);
    if (d->raw.eof) d->onEof();
}

void MpvPlayer::pause() { if (d->hasMedia) d->setPlaying(false); }
void MpvPlayer::seek(double time) { d->seek(time, false); }

void MpvPlayer::setSpeed(double speed) {
    if (!std::isfinite(speed)) return;
    speed = std::clamp(speed, 0.25, 4.0);
    if (speed == d->speed) return;
    const double before = playSpeed();
    d->speed = speed;
    d->clock.setRate(speed);
    d->set("speed", speed);
    if (playSpeed() != before) emit speedChanged();
}

bool MpvPlayer::isPlaying() const { return d->hasMedia && d->playing && !d->ended && !d->recovery.gaveUp; }

double MpvPlayer::currentTime() const {
    if (!d->hasMedia) return 0;
    if (d->recovery.active || d->recovery.landing || d->recovery.gaveUp) return d->recovery.position;
    if (d->seeking.active) return d->seeking.target;
    const double t = std::max(0.0, d->clock.value());
    return d->film.duration > 0 ? std::min(t, d->film.duration) : t;
}

double MpvPlayer::duration() const { return d->film.duration; }
double MpvPlayer::speed() const { return d->speed; }
bool MpvPlayer::isSeeking() const {
    return d->hasMedia && (d->film.loading || d->seeking.active || d->recovery.active || d->recovery.landing);
}

void MpvPlayer::open(const QString& pathOrUrl, double startAt) { d->open({pathOrUrl}, false, startAt); }
void MpvPlayer::openMany(const QStringList& paths, bool append) { d->open(paths, append, -1); }

void MpvPlayer::closeMedia() {
    d->waiting = {};
    d->noSurface.stop();
    d->broken = {};
    ++d->switching;
    cancelRemoteStreams();
    d->command({"stop"}, [this](int, const QVariant&) { --d->switching; });
    d->raw.playlist.clear();
    d->raw.playlistPos = -1;
    d->reset();
}

void MpvPlayer::stepFrame(int direction) {
    if (!d->hasMedia || !d->film.loaded || !direction) return;
    if (d->ended && direction > 0) return;
    d->setEnded(false);
    if (d->playing) d->setPlaying(false);
    d->command({direction > 0 ? "frame-step" : "frame-back-step"}, [this, no = d->filmNo](int, const QVariant&) {
        // Paused people in the room must see the same frame.
        QTimer::singleShot(120, d.get(), [this, no] {
            d->get("time-pos", [this, no](int e, const QVariant& v) {
                if (no != d->filmNo || e < 0 || d->playing) return;
                d->clock.jump(v.toDouble());
                d->positionMoved(true);
                emit seekLanded();
            });
        });
    });
}

void MpvPlayer::next() {
    if (d->raw.playlistPos + 1 < d->raw.playlist.size()) d->playIndex(d->raw.playlistPos + 1);
    else if (d->repeat() == QLatin1String("all") && d->raw.playlist.size() > 1) d->playIndex(0);
    else if (d->mayUseFolder()) d->playFolderNext();
}

void MpvPlayer::previous() {
    if (d->raw.playlistPos > 0) d->playIndex(d->raw.playlistPos - 1);
    else if (d->repeat() == QLatin1String("all") && d->raw.playlist.size() > 1) d->playIndex(int(d->raw.playlist.size()) - 1);
}

void MpvPlayer::playlistPlay(int index) {
    if (index >= 0 && index < d->raw.playlist.size()) d->playIndex(index);
}

void MpvPlayer::playlistRemove(int index) {
    if (index < 0 || index >= d->raw.playlist.size()) return;
    if (index == d->raw.playlistPos && d->raw.playlist.size() == 1) { closeMedia(); return; }
    d->folderMode = false;
    if (index == d->raw.playlistPos) {
        // mpv goes on with the entry that takes this place, or stops at the end of the list.
        if (index + 1 >= d->raw.playlist.size()) d->playIndex(index - 1);
        else d->cancelRecovery();
    }
    d->command({"playlist-remove", QString::number(index)});
}

void MpvPlayer::playlistMove(int from, int to) {
    const int n = int(d->raw.playlist.size());
    if (from == to || from < 0 || to < 0 || from >= n || to >= n) return;
    d->folderMode = false;
    // mpv puts the entry before the second one.
    d->command({"playlist-move", QString::number(from), QString::number(to > from ? to + 1 : to)});
}

void MpvPlayer::playlistShuffle() {
    if (d->raw.playlist.size() < 2) return;
    d->folderMode = false;
    d->command({"playlist-shuffle"});
    // The film that plays comes first, so that all others still follow.
    d->get("playlist-pos", [this](int e, const QVariant& v) {
        if (e >= 0 && v.toInt() > 0) d->command({"playlist-move", QString::number(v.toInt()), "0"});
    });
    emit osd(tr("Playlist shuffled"));
}

// Everything except the film that plays.
void MpvPlayer::Private::clearList() {
    if (raw.playlist.isEmpty()) return;
    folderMode = false; // an emptied list does not refill itself from the folder
    folderNext.clear();
    if (hasMedia) {
        command({"playlist-clear"});
    } else {
        command({"stop"});
        raw.playlist.clear();
        raw.playlistPos = -1;
    }
    emit q->playlistChanged();
}

void MpvPlayer::retry() {
    if (d->recovery.gaveUp) { d->setPlaying(true); d->recover({}, true); return; }
    if (d->hasMedia || d->broken.path.isEmpty()) return;
    const auto b = d->broken;
    if (d->raw.playlist.size() > 1) {
        for (int i = 0; i < d->raw.playlist.size(); ++i)
            if (d->raw.playlist[i].toMap()["filename"] == b.path) {
                d->beginFilm(b.path, b.position);
                d->playIndex(i);
                d->setLoading(true);
                return;
            }
    }
    open(b.path, b.position);
}

void MpvPlayer::openRemoteFile(const QString& id, const QString& name, qint64 size, double startAt) {
    Q_UNUSED(size); // the file itself says
    d->open({remoteUrl(id, name)}, false, startAt);
}

bool MpvPlayer::hasMedia() const { return d->hasMedia; }
bool MpvPlayer::loading() const { return d->film.loading; }
QString MpvPlayer::path() const { return d->film.path; }
QString MpvPlayer::title() const { return d->film.title; }
bool MpvPlayer::isStream() const { return d->film.stream; }
bool MpvPlayer::isLive() const { return d->film.stream && d->film.loaded && d->film.duration <= 0 && d->recovery.knownDuration <= 0; }
bool MpvPlayer::hasVideo() const { return d->film.hasVideo; }
QSize MpvPlayer::videoSize() const { return d->film.size; }
QString MpvPlayer::videoInfo() const { return d->film.info; }
bool MpvPlayer::playingNow() const { return d->hasMedia && d->playing; }
double MpvPlayer::position() const { return currentTime(); }
double MpvPlayer::mediaDuration() const { return d->film.duration; }
double MpvPlayer::bufferedTo() const { return d->film.stream ? d->raw.cacheTime : 0; }
bool MpvPlayer::buffering() const { return d->hasMedia && (d->raw.pausedForCache || d->recovery.active); }
int MpvPlayer::bufferPercent() const { return d->raw.pausedForCache ? std::clamp(d->raw.cachePercent, 0, 100) : 100; }
bool MpvPlayer::recovering() const { return d->recovering(); }
bool MpvPlayer::ended() const { return d->ended; }
double MpvPlayer::playSpeed() const { return shownSpeed(d->speed, m_guest); }
mpv_handle* MpvPlayer::mpv() const { return d->mpv; }
