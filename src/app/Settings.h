#pragma once

#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>

// Every user setting, once: X(type, name, setter, default).
// The name is the QML property and the key in settings.json. Values are range-checked
// in Settings.cpp (clampValue) both on load and on set, so a hand-edited or damaged file
// can never put the app in a bad state.
#define SYNCPLAY_SETTINGS(X)                                                   \
    /* you */                                                                  \
    X(QString, nickname, setNickname, defaultNickname()) /* "" sets the default */ \
    /* look */                                                                 \
    X(QString, theme, setTheme, QStringLiteral("glass"))                       \
    X(QColor, accent, setAccent, QColor()) /* invalid = the theme's own */     \
    X(bool, accentFromVideo, setAccentFromVideo, false)                        \
    X(double, glassStrength, setGlassStrength, 0.62) /* tint opacity 0.3..0.95 */ \
    X(double, uiScale, setUiScale, 1.0)                                        \
    X(bool, reduceMotion, setReduceMotion, false)                              \
    X(QString, chatMode, setChatMode, QStringLiteral("side")) /* side|float|hidden */ \
    X(QString, chatModeFullscreen, setChatModeFullscreen, QStringLiteral("float")) \
    X(bool, chatOverVideo, setChatOverVideo, true) /* false = film shrinks beside it */ \
    X(double, chatWidth, setChatWidth, 384.0)                                  \
    X(double, chatTextSize, setChatTextSize, 16.0)                             \
    X(bool, chatPopups, setChatPopups, true)                                   \
    X(bool, chatSound, setChatSound, true)                                     \
    X(bool, keepChatHistory, setKeepChatHistory, true)                         \
    X(bool, loadChatImages, setLoadChatImages, true) /* small images peers send */ \
    /* playback */                                                             \
    X(double, volume, setVolume, 80.0) /* 0..130 */                            \
    X(bool, muted, setMuted, false)                                            \
    X(double, speed, setSpeed, 1.0)                                            \
    X(double, seekStep, setSeekStep, 5.0)                                      \
    X(bool, resumePlayback, setResumePlayback, true)                           \
    X(bool, autoNextInFolder, setAutoNextInFolder, true)                       \
    X(QString, repeatMode, setRepeatMode, QStringLiteral("off")) /* off|one|all */ \
    X(bool, seekPreviews, setSeekPreviews, true)                               \
    X(QString, audioDevice, setAudioDevice, QStringLiteral("auto"))            \
    X(bool, normalizeAudio, setNormalizeAudio, false)                          \
    X(QString, screenshotDir, setScreenshotDir, QString()) /* "" = Pictures/SyncPlay */ \
    X(QString, streamQuality, setStreamQuality, QStringLiteral("best")) /* best|2160|1440|1080|720|480|audio */ \
    /* picture */                                                              \
    X(QString, videoQuality, setVideoQuality, QStringLiteral("auto")) /* auto|high|fast */ \
    X(bool, hardwareDecoding, setHardwareDecoding, true)                       \
    X(double, brightness, setBrightness, 0.0)                                  \
    X(double, contrast, setContrast, 0.0)                                      \
    X(double, saturation, setSaturation, 0.0)                                  \
    X(double, gamma, setGamma, 0.0)                                            \
    X(double, hue, setHue, 0.0)                                                \
    X(QString, toneMapping, setToneMapping, QStringLiteral("auto")) /* names as in mpv, see Settings.cpp */ \
    X(double, toneMappingParam, setToneMappingParam, 0.0)                      \
    X(double, targetPeak, setTargetPeak, 0.0) /* 0 = automatic */              \
    X(QStringList, shaders, setShaders, QStringList())                         \
    /* subtitles */                                                            \
    X(bool, subtitlesOn, setSubtitlesOn, true)                                 \
    X(QString, subFont, setSubFont, QString())                                 \
    X(double, subSize, setSubSize, 36.0)                                       \
    X(QColor, subColor, setSubColor, QColor(255, 255, 255))                    \
    X(double, subOpacity, setSubOpacity, 1.0)                                  \
    X(double, subBorder, setSubBorder, 2.0)                                    \
    X(double, subShadow, setSubShadow, 1.0)                                    \
    X(double, subSpacing, setSubSpacing, 0.0)                                  \
    X(double, subPosition, setSubPosition, 90.0)                               \
    X(double, subMarginX, setSubMarginX, 0.0)                                  \
    X(double, subMarginY, setSubMarginY, 0.0)                                  \
    X(int, subAlignX, setSubAlignX, 1) /* 0 left 1 centre 2 right */           \
    X(int, subAlignY, setSubAlignY, 2) /* 0 top 1 centre 2 bottom */           \
    X(bool, subBold, setSubBold, false)                                        \
    X(bool, subItalic, setSubItalic, false)                                    \
    X(bool, subOverrideStyle, setSubOverrideStyle, false) /* also restyle ASS */ \
    X(QString, openSubsApiKey, setOpenSubsApiKey, QString())                   \
    X(QString, openSubsLanguages, setOpenSubsLanguages, QStringLiteral("en"))  \
    /* together */                                                             \
    X(bool, guestsCanControl, setGuestsCanControl, true)                       \
    X(bool, waitForEveryone, setWaitForEveryone, false) /* pause while someone buffers */ \
    X(bool, internetRooms, setInternetRooms, true) /* reach friends on other networks */ \
    X(bool, announceOnLan, setAnnounceOnLan, true) /* show my room to PCs on this network */ \
    X(bool, letGuestsStreamFile, setLetGuestsStreamFile, true) /* friends without the file watch mine */ \
    X(int, port, setPort, 49152)                                               \
    X(QString, networkInterface, setNetworkInterface, QString())               \
    X(QString, roomPassword, setRoomPassword, QString())                       \
    X(bool, keepCode, setKeepCode, false) /* the same room code every time */  \
    X(QString, roomCode, setRoomCode, QString()) /* that code; stored like a password */ \
    X(QString, lastJoin, setLastJoin, QString())                               \
    X(bool, useSystemProxy, setUseSystemProxy, false)                          \
    /* voice */                                                                \
    X(double, voiceVolume, setVoiceVolume, 70.0)                               \
    X(double, voiceThreshold, setVoiceThreshold, 0.0)                          \
    X(QString, microphone, setMicrophone, QString()) /* "" = Windows default */ \
    X(bool, noiseSuppression, setNoiseSuppression, true)                       \
    X(bool, echoCancellation, setEchoCancellation, true)                       \
    X(bool, pushToTalk, setPushToTalk, false)                                  \
    X(bool, duckFilmWhenTalking, setDuckFilmWhenTalking, true)                 \
    /* app */                                                                  \
    X(bool, keepOnTop, setKeepOnTop, false)                                    \
    X(bool, pauseWhenMinimised, setPauseWhenMinimised, false)                  \
    X(bool, checkForUpdates, setCheckForUpdates, true)                         \
    X(bool, fileLogging, setFileLogging, false)                                \
    X(bool, showInOpenWith, setShowInOpenWith, true) /* through App.setOpenWithRegistered */ \
    X(QString, windowState, setWindowState, QString()) /* geometry, opaque */  \
    X(bool, importedFromV1, setImportedFromV1, false)

class Settings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    static Settings* instance();
    static Settings* create(QQmlEngine*, QJSEngine*);

#define X(type, name, setter, def) \
    Q_PROPERTY(type name READ name WRITE setter NOTIFY name##Changed)
    SYNCPLAY_SETTINGS(X)
#undef X

#define X(type, name, setter, def) \
    type name() const { return m_##name; } \
    void setter(const type& value);
    SYNCPLAY_SETTINGS(X)
#undef X

    // Loads settings.json (or, the first time, imports 1.x's config.json read-only).
    void load();
    // Writes at once: temp file + atomic replace. Changes are also saved 1 s after the last one,
    // on a worker thread; what could not be written is tried again. The file holds only what the user changed; everything else in it
    // (settings of a newer version, or of a second window) is left alone.
    Q_INVOKABLE void save();
    Q_INVOKABLE void clearAccent(); // back to the theme's own colour
    Q_INVOKABLE void resetPicture();
    Q_INVOKABLE void resetSubtitleStyle();

    // %APPDATA%/SyncPlay2, or SYNCPLAY_DATA_DIR. Created on demand.
    static QString dataDir();
    static bool testMode(); // SYNCPLAY_TEST=1
    // What friends see until the user types a name: the first name of the Windows user, else the
    // account name. Looked up once, on this PC only.
    static QString defaultNickname();
    static QString firstName(const QString& displayName, const QString& account);
    // 1.x's config.json, read-only; empty when there is none. In test mode only from
    // SYNCPLAY_V1_DIR, so a test never sees the owner's real data.
    static QJsonObject v1Config();

signals:
#define X(type, name, setter, def) void name##Changed();
    SYNCPLAY_SETTINGS(X)
#undef X

private:
    explicit Settings(QObject* parent = nullptr);
    void scheduleSave();
    void retrySave();
    void takeBackFailed();
    void apply(const QJsonObject& file);
    void importV1(const QJsonObject& v1);
#define X(type, name, setter, def) type m_##name = def;
    SYNCPLAY_SETTINGS(X)
#undef X
    QTimer m_saveTimer;
    QJsonObject m_pending; // changed since the last write; null = back to the default
};
