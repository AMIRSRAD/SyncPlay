#pragma once

#include <QElapsedTimer>
#include <QCoreApplication>
#include <QHash>
#include <QMetaMethod>
#include <QPointer>
#include <QRegularExpression>
#include <QThreadPool>
#include <QTimer>
#include <QVariant>

#include <functional>
#include <memory>

#include "FilmDelays.h"
#include "MpvPlayer.h"
#include "PlayerLog.h"
#include "PlayerUtil.h"
#include "SeekPreview.h"
#include "VideoSurface.h"

struct mpv_event;
struct mpv_event_property;
struct mpv_event_end_file;
struct mpv_node;

// The film's time between mpv's reports. mpv moves its position in steps of a video frame;
// the sync engine compares positions to within 50 ms, so it gets a clock that runs evenly and
// is pulled gently towards what mpv says.
class FilmClock {
public:
    FilmClock() { m_timer.start(); }
    double value() const;
    void jump(double position);
    void observe(double position);
    void setRate(double rate) { rebase(); m_rate = rate; }
    void setRunning(bool on) { if (on != m_running) { rebase(); m_running = on; m_fresh = true; } }
    bool running() const { return m_running; }

private:
    void rebase();
    QElapsedTimer m_timer;
    double m_base = 0, m_rate = 1;
    qint64 m_since = 0;    // ns when m_base was true
    qint64 m_heard = 0;    // ns of mpv's last report
    bool m_running = false, m_fresh = true;
};

struct MpvPlayer::Private : public QObject {
    Private(MpvPlayer* player, bool withMpv);
    ~Private() override;

    MpvPlayer* q;
    mpv_handle* mpv = nullptr;
    std::shared_ptr<VideoSurface> surface;
    std::unique_ptr<SeekPreview> preview;

    // --- talking to mpv, never waiting for it
    using Reply = std::function<void(int error, const QVariant& result)>;
    void command(const QStringList& args, Reply reply = {});
    void set(const char* name, const QVariant& value);
    void get(const char* name, Reply reply);
    void drain();
    QList<std::function<void()>> afterDrain;
    void onEvent(mpv_event* event);
    void onProperty(quint64 id, const QVariant& value);
    void shutdown(); // safe to call twice, and with or without a QGuiApplication
    // work() runs on another thread (disks and dead network drives may block it), then(result) on
    // this one, unless the player is gone by then. work() must not touch the player.
    template <class Work, class Then> void aside(Work work, Then then) {
        QThreadPool::globalInstance()->start([d = QPointer<Private>(this), work = std::move(work), then = std::move(then)] {
            auto result = work();
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(app, [d, then, result] { if (d && !d->closing) then(result); }, Qt::QueuedConnection);
        });
    }
    std::atomic<bool> woken{false};
    quint64 nextId = 1;
    QHash<quint64, Reply> replies;
    QHash<quint64, QByteArray> setNames;
    int refused = 0; // settings mpv did not accept; must stay 0
    bool closing = false;

    // --- the film
    struct Film {
        QString path, title;
        QString pageTitle;      // from yt-dlp
        bool stream = false, remote = false, page = false;
        bool loading = false;   // until the first picture
        bool loaded = false;    // mpv has opened it
        bool opened = false;    // it has worked at least once
        bool restarted = false; // its first picture is out
        double duration = 0;
        double start = 0;       // where it was told to begin
        bool resumed = false;   // that place came from the library
        QSize size;
        QString info;
        bool hasVideo = false, moving = false; // moving: not just a cover picture
        double fps = 0;
        bool endKnown = false, endAsked = false; // it stops before its length says: looked into, being looked into
        struct Added { QString path; bool audio, on = true; };
        QList<Added> added;     // subtitles and sound from other files; a reload forgets them
    } film;
    quint64 openNo = 0; // only the newest wish counts when a folder was slow to read
    quint64 filmNo = 0; // answers that arrive for an older film are dropped
    bool hasMedia = false, playing = false, ended = false;
    bool backIn = false; // dragged back into the film after its end: it plays on when the hand lets go
    int switching = 0;  // open/stop commands on their way: events still belong to the old film
    double speed = 1;
    FilmClock clock;
    qint64 lastPositionSignal = 0;
    quint64 drawnAtOpen = 0;
    bool shown = false;

    struct Raw { // as mpv last reported
        double timePos = 0, cacheTime = 0;
        bool coreIdle = true, pausedForCache = false, eof = false;
        int cachePercent = 100, playlistPos = -1;
        QVariantList playlist, tracks, chapters, devices;
        QVariantMap video;
        double fps = 0;
        double loopA = -1, loopB = -1;
    } raw;
    double subDelay = 0, audioDelay = 0;
    FilmDelays delays;
    QTimer saveDelays;
    void applyDelays(FilmDelays::Pair d);
    void rememberDelays();
    void askPageTitle();
    QString repeat() const; // off for a guest
    QStringList log; // last complaints of mpv, to explain a failure

    struct Open { QStringList paths; bool append = false; double start = -1; bool valid = false; } waiting;
    void open(const QStringList& paths, bool append, double start);
    void load(const Open& o);
    void send(const QStringList& paths);
    void sendNow(const QStringList& paths);
    void beginFilm(const QString& path, double start);
    void onLoadHook(quint64 hook);
    void onFileLoaded();
    void finishLoading(const QVariantMap& p);
    void onRestart();
    void onEndFile(const mpv_event_end_file* e, const QVariantList& list);
    void onEof();
    void brokeOff(double at, bool there);
    void updateTracks();
    void updateVideoInfo();
    void updateClock();
    void updateAwake();
    void updatePictureShown();
    void setPlaying(bool on);
    void setLoading(bool on);
    void setEnded(bool on);
    void reset(); // nothing is open any more
    void positionMoved(bool now);
    void fail(const QString& message);
    struct { QString path; double position = 0; } broken; // for retry()
    double pendingStart = -1; // for the next load of film.path
    bool fresh = false;       // a newly opened film: no track numbers from the one before
    bool pictureOff = false;  // the video track is off because nothing can draw it
    int videoTrack = 0;
    void onSurfaceReady(bool ready);
    QTimer noSurface, missingPicture;
    int missingTries = 0;

    // --- seeking
    struct Seek {
        bool active = false, quick = false, seen = false;
        double target = 0;
        int sent = 0; // commands mpv has not taken yet
        qint64 at = 0;
    } seeking;
    QTimer exactSeek;
    void seek(double time, bool quick);
    void sendSeek(double time, bool exact);
    void landed();

    // --- playlist
    QString folderNext;   // next film of the folder, when the current one ends
    bool folderMode = false; // the playlist began with a single file
    void findFolderNext();
    bool mayUseFolder() const;
    void playIndex(int index);
    bool playFolderNext();
    void clearList();

    // --- streams
    struct Recovery {
        bool active = false, sent = false, gaveUp = false, landing = false;
        bool moved = false; // somebody chose another place meanwhile
        int tries = 0, index = -1;
        double position = 0, knownDuration = 0, cutAt = -1;
        double lastPos = -1;
        qint64 lastMove = 0;
    } recovery;
    QTimer retryTimer, watchdog, landingLimit;
    bool recovering() const { return recovery.active || recovery.landing; }
    int stallMs = 25000, backoffMs = 1000; // shortened by tests
    void recover(const QString& reason, bool now);
    void bufferingChanged();
    void reloadNow();
    void finishRecovery();
    void cancelRecovery();
    void watchStream();
    void streamMoved(double pos);
    QString ytDlp;
    QList<std::pair<QByteArray, QByteArray>> ytDlpOptions();
    void lookForYtDlp(std::function<void()> then);
    void applyStreamQuality(bool reload);
    int bestCap = 0;     // what "best" may mean after this PC could not keep up; 0 = the screen
    int tooMuch = 0;     // seconds
    void judgeFrames(qint64 droppedInASecond);

    // --- settings
    void bindSettings();
    void applySubtitles();
    void applyShaders();
    void applyAudioDevice();
    void applyProxy();
    QString proxy;
    void applyView();
    double lift = 0;                 // see subtitleLift
    void placeSubtitles();
    QString aspect = QStringLiteral("auto");
    double zoom = 1;
    int rotation = 0;
    double duck = 1, duckNow = 1;
    QTimer duckTimer;

    // --- picture quality
    int quality = -1, qualityCap = 2; // 0 fast, 1 balanced, 2 high
    qint64 drops = 0, dropsAt = 0;
    int slowSeconds = 0;
    QTimer second; // once a second while playing: quality, picture colour, statistics
    void onSecond();
    void onColor(const QImage& small);
    void applyQuality();
    QColor color;
    bool statsOn = false;
    QVariantList stats;
    void updateStats();
    QHash<QString, QVariant> statValues;

    bool awake = false;
};
