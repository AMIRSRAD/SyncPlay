#pragma once

#include <QColor>
#include <QImage>
#include <QMetaMethod>
#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include <memory>

#include "core/playback_controller.h"

struct mpv_handle;

// The film. Owns the mpv core; the picture is drawn by VideoItem.
// QML name: Player. The UI reads it freely but starts/stops/seeks through Control.
class MpvPlayer : public QObject, public PlaybackController {
    Q_OBJECT
    QML_NAMED_ELEMENT(Player)
    QML_SINGLETON

    Q_PROPERTY(bool hasMedia READ hasMedia NOTIFY mediaChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)       // opening, before the first frame
    Q_PROPERTY(QString path READ path NOTIFY mediaChanged)            // file path or URL as opened
    Q_PROPERTY(QString title READ title NOTIFY mediaChanged)          // readable name
    Q_PROPERTY(bool isStream READ isStream NOTIFY mediaChanged)
    Q_PROPERTY(bool isLive READ isLive NOTIFY durationChanged)        // stream without a duration
    Q_PROPERTY(bool hasVideo READ hasVideo NOTIFY videoInfoChanged)
    Q_PROPERTY(QSize videoSize READ videoSize NOTIFY videoInfoChanged)
    Q_PROPERTY(QString videoInfo READ videoInfo NOTIFY videoInfoChanged) // "4K HDR, HEVC, 24 fps"

    Q_PROPERTY(bool playing READ playingNow NOTIFY playingChanged)    // user intent: not paused
    Q_PROPERTY(double position READ position NOTIFY positionChanged)
    Q_PROPERTY(double duration READ mediaDuration NOTIFY durationChanged)
    Q_PROPERTY(double bufferedTo READ bufferedTo NOTIFY bufferedChanged) // seconds, streams only
    Q_PROPERTY(bool buffering READ buffering NOTIFY bufferingChanged)
    Q_PROPERTY(int bufferPercent READ bufferPercent NOTIFY bufferingChanged)
    Q_PROPERTY(bool recovering READ recovering NOTIFY bufferingChanged)  // reconnecting a dropped stream
    Q_PROPERTY(bool ended READ ended NOTIFY endedChanged)
    Q_PROPERTY(double speed READ playSpeed NOTIFY speedChanged)

    // [{id, title, language, codec, external, selected, label}] label is ready to show.
    Q_PROPERTY(QVariantList audioTracks READ audioTracks NOTIFY tracksChanged)
    Q_PROPERTY(QVariantList subtitleTracks READ subtitleTracks NOTIFY tracksChanged)
    Q_PROPERTY(int audioTrack READ audioTrack WRITE setAudioTrack NOTIFY tracksChanged)       // 0 = off
    Q_PROPERTY(int subtitleTrack READ subtitleTrack WRITE setSubtitleTrack NOTIFY tracksChanged)
    Q_PROPERTY(double audioDelay READ audioDelay WRITE setAudioDelay NOTIFY delaysChanged)
    Q_PROPERTY(double subtitleDelay READ subtitleDelay WRITE setSubtitleDelay NOTIFY delaysChanged)

    Q_PROPERTY(QVariantList chapters READ chapters NOTIFY chaptersChanged) // [{title, time}]
    // [{index, title, path, current}]
    Q_PROPERTY(QVariantList playlist READ playlist NOTIFY playlistChanged)
    Q_PROPERTY(int playlistIndex READ playlistIndex NOTIFY playlistChanged)
    Q_PROPERTY(bool hasNext READ hasNext NOTIFY playlistChanged)
    Q_PROPERTY(bool hasPrevious READ hasPrevious NOTIFY playlistChanged)
    Q_PROPERTY(double loopStart READ loopStart NOTIFY loopChanged)    // -1 = not set
    Q_PROPERTY(double loopEnd READ loopEnd NOTIFY loopChanged)
    Q_PROPERTY(QVariantList audioDevices READ audioDevices NOTIFY audioDevicesChanged) // [{name, label}]

    Q_PROPERTY(QString aspect READ aspect WRITE setAspect NOTIFY viewChanged)  // "auto","16:9","4:3","21:9","fill"
    Q_PROPERTY(double zoom READ zoom WRITE setZoom NOTIFY viewChanged)         // 1 = fit
    Q_PROPERTY(int rotation READ rotation WRITE setRotation NOTIFY viewChanged) // 0/90/180/270
    // How much of the picture's height the controls cover at the bottom, 0 to 1. Subtitles stay above it.
    Q_PROPERTY(double subtitleLift READ subtitleLift WRITE setSubtitleLift NOTIFY viewChanged)

    // Lively colour of the current picture, for Settings.accentFromVideo and ambient glow.
    Q_PROPERTY(QColor pictureColor READ pictureColor NOTIFY pictureColorChanged)
    // Lines for the "playback details" overlay; updated once a second while statsOn.
    Q_PROPERTY(bool statsOn READ statsOn WRITE setStatsOn NOTIFY statsChanged)
    Q_PROPERTY(QVariantList stats READ stats NOTIFY statsChanged)     // [{name, value}]
    // Which attempt to bring a dropped stream back is running (1..5), 0 = none.
    Q_PROPERTY(int recoverAttempt READ recoverAttempt NOTIFY bufferingChanged)
    // A stream was lost for good: true until play(), another film or closeMedia().
    Q_PROPERTY(bool gaveUp READ gaveUp NOTIFY gaveUpChanged)
    // The picture of the current film is on screen (VideoItem.showing without the item).
    Q_PROPERTY(bool pictureShown READ pictureShown NOTIFY pictureShownChanged)

public:
    static MpvPlayer* instance();
    static MpvPlayer* create(QQmlEngine*, QJSEngine*);
    ~MpvPlayer() override;

    // --- PlaybackController: used by the session core on the GUI thread, never blocks.
    bool loadFile(const std::string& path) override;
    void play() override;
    void pause() override;
    void seek(double time) override;
    void setSpeed(double speed) override;
    bool isPlaying() const override;
    double currentTime() const override; // interpolated between mpv updates, so sync sees a smooth clock
    double duration() const override;
    double speed() const override;
    bool isSeeking() const override;

    // --- UI
    Q_INVOKABLE void open(const QString& pathOrUrl, double startAt = -1); // replaces the playlist
    Q_INVOKABLE void openMany(const QStringList& paths, bool append = false);
    Q_INVOKABLE void closeMedia();
    Q_INVOKABLE void stepFrame(int direction);
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void playlistPlay(int index);
    Q_INVOKABLE void playlistRemove(int index);
    Q_INVOKABLE void playlistMove(int from, int to);
    Q_INVOKABLE void playlistShuffle();
    Q_INVOKABLE void clearPlaylist() { emit clearRequested(); } // the film that plays stays
    Q_INVOKABLE void addSubtitle(const QString& path);
    Q_INVOKABLE void addExternalAudio(const QString& path);
    Q_INVOKABLE void cycleSubtitle();
    Q_INVOKABLE void cycleAudio();
    Q_INVOKABLE void toggleLoopPoint(); // A, then B, then clear
    Q_INVOKABLE void clearLoop();
    // While the seek bar is dragged: quick seeks to key frames. Finish with seek(), which is
    // exact and is the one that raises seekLanded.
    Q_INVOKABLE void scrub(double time) { emit scrubRequested(time); }
    // Saves to Settings.screenshotDir and toasts. withSubtitles: as shown on screen.
    Q_INVOKABLE void screenshot(bool withSubtitles = false);
    Q_INVOKABLE void retry(); // after an error, keeps the position
    // Picture under the seek bar. Answers with previewReady; image://preview/<token> shows it.
    Q_INVOKABLE void requestPreview(double time);
    // Current film frame scaled to fit, for posters and "share this moment". Null if none.
    void grabFrame(QSize maxSize, std::function<void(QImage)> done);

    bool hasMedia() const; bool loading() const; QString path() const; QString title() const;
    bool isStream() const; bool isLive() const; bool hasVideo() const; QSize videoSize() const;
    QString videoInfo() const; bool playingNow() const; double position() const; double mediaDuration() const;
    double bufferedTo() const; bool buffering() const; int bufferPercent() const; bool recovering() const;
    bool ended() const; double playSpeed() const;
    QVariantList audioTracks() const; QVariantList subtitleTracks() const;
    int audioTrack() const; void setAudioTrack(int id); int subtitleTrack() const; void setSubtitleTrack(int id);
    double audioDelay() const; void setAudioDelay(double s); double subtitleDelay() const; void setSubtitleDelay(double s);
    QVariantList chapters() const; QVariantList playlist() const; int playlistIndex() const;
    bool hasNext() const; bool hasPrevious() const; double loopStart() const; double loopEnd() const;
    QVariantList audioDevices() const;
    QString aspect() const; void setAspect(const QString& a); double zoom() const; void setZoom(double z);
    int rotation() const; void setRotation(int degrees);
    double subtitleLift() const; void setSubtitleLift(double share);
    QColor pictureColor() const; bool statsOn() const; void setStatsOn(bool on); QVariantList stats() const;

    // Lowers the film while friends talk (0..1). Animated inside.
    void setDuck(double factor);
    // Guest watching the host's file: reads come from the session (see src/session/RemoteFile.h).
    void openRemoteFile(const QString& id, const QString& name, qint64 size, double startAt);

    // Session, whenever either changes. In a room the player must not wander off to the next file
    // of the folder by itself, and a guest must not repeat a film alone: the host decides.
    void setRoomActive(bool active, bool guest = false) {
        if (m_roomActive == active && m_guest == (active && guest)) return;
        m_roomActive = active;
        m_guest = active && guest;
        emit playlistChanged();
        emit speedChanged(); // a guest sees the room's speed, not the small corrections to it
    }
    int recoverAttempt() const { return m_recoverAttempt; }
    bool pictureShown() const { return m_pictureShown; }
    bool gaveUp() const { return m_gaveUp; }
    // Path of a film opened with openRemoteFile: "syncplay-remote://<id>/<name>".
    static bool isRemotePath(const QString& path) { return path.startsWith(QLatin1String("syncplay-remote://")); }

    mpv_handle* mpv() const; // VideoItem only

signals:
    void mediaChanged(); void loadingChanged(); void videoInfoChanged(); void playingChanged();
    void positionChanged(); void durationChanged(); void bufferedChanged(); void bufferingChanged();
    void endedChanged(); void speedChanged(); void tracksChanged(); void delaysChanged();
    void chaptersChanged(); void playlistChanged(); void loopChanged(); void audioDevicesChanged();
    void viewChanged(); void pictureColorChanged(); void statsChanged(); void pictureShownChanged();
    void gaveUpChanged();

    void fileLoaded();            // a new file is ready (session: identify and announce it)
    void seekLanded();            // MPV_EVENT_PLAYBACK_RESTART (session: broadcast now)
    void reloadStarted();         // stream recovery: position is meaningless until reloadFinished
    void reloadFinished();
    void failed(const QString& message);
    void previewReady(double time, const QString& source);
    // Short confirmation over the film: "Volume 80", "Subtitles off".
    void osd(const QString& text);
    void scrubRequested(double time); // internal: scrub()
    void clearRequested();            // internal: clearPlaylist()

private:
    explicit MpvPlayer(QObject* parent = nullptr);
    bool colorWanted() const { return isSignalConnected(QMetaMethod::fromSignal(&MpvPlayer::pictureColorChanged)); }
    // Inline members, so that a stand-in for the interface needs little.
    bool m_roomActive = false, m_guest = false, m_pictureShown = false, m_gaveUp = false;
    int m_recoverAttempt = 0;
    struct Private;
    std::unique_ptr<Private> d;
    friend class VideoItem;
    friend struct PlayerProbe; // tests
};
