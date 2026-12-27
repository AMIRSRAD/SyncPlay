#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QQmlEngine>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

// The only way the UI plays, pauses, seeks or changes speed.
// Alone: acts on the Player. Host: acts and tells everyone. Guest: asks the host, or
// explains (toast) that the host has locked the controls.
class Control : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    static Control* instance();
    static Control* create(QQmlEngine*, QJSEngine*);

    Q_INVOKABLE void toggle();
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void seek(double seconds);      // exact
    Q_INVOKABLE void scrub(double seconds);     // while dragging: fast keyframe seeks, not sent to others
    Q_INVOKABLE void seekBy(double seconds);
    Q_INVOKABLE void setSpeed(double speed);    // 0.25..4
    // Opens media the right way for the current role: a guest keeps the room and compares
    // files; a host announces it; a URL is shared with the room.
    Q_INVOKABLE void open(const QString& pathOrUrl);

    // Where the film will be once the seeks under way have landed.
    double target() const;
    int opens() const { return m_opens; } // films opened so far

private:
    explicit Control(QObject* parent = nullptr);
    void setup();
    bool asGuest() const;      // the host decides
    bool allowed();            // false after telling the user that the controls are locked
    void setPlaying(bool on);
    void goTo(double seconds); // remembers the target, sends at most every 100 ms
    void sendSeek();
    void landed();
    void ask();                // starts waiting for the host's answer
    void answerDue();          // says so when nothing came of it
    bool seekAnswered() const;
    static double hostPlace(); // guest: where the host's film is now

    bool m_ready = false;
    int m_opens = 0;
    double m_target = -1.0;    // seek under way, -1 = none
    QElapsedTimer m_targetSince, m_lastSent, m_lastScrub, m_lockedToast, m_askedSince;
    QTimer m_seekTimer, m_scrubTimer, m_answerTimer;
    double m_scrub = -1.0;
    bool m_asked = false;      // guest: waiting for the host to do m_askedPlaying
    bool m_askedPlaying = false;
    bool m_askedSeek = false, m_askedSpeed = false;
    double m_seekFrom = 0.0, m_seekTo = 0.0, m_speedFrom = 1.0, m_speedTo = 1.0;
    QElapsedTimer m_seekAsked;
    double m_skipped = 0.0;    // by quick presses in one direction, as shown over the film
    QElapsedTimer m_skipSince;
    bool m_failed = false;     // the media could not be opened or was lost
};
