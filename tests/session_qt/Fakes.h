#pragma once

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <cstdio>
#include <functional>
#include <memory>

#include <rtc/rtc.hpp>

#include "core/playback_controller.h"
#include "sync/sync_session.h"

// ---------------------------------------------------------------- checks and cases

extern int g_failed;
#define CHECK(cond)                                                                     \
    do {                                                                                \
        const bool ok_ = bool(cond);                                                    \
        std::printf("%s  %s:%d  %s\n", ok_ ? "ok  " : "FAIL", __FUNCTION__, __LINE__, #cond); \
        if (!ok_) ++g_failed;                                                           \
    } while (0)
// Prints both sides when they differ.
#define SAME(a, b)                                                                      \
    do {                                                                                \
        const auto a_ = (a); const decltype(a_) b_ = (b);                               \
        const bool ok_ = a_ == b_;                                                      \
        std::printf("%s  %s:%d  %s\n", ok_ ? "ok  " : "FAIL", __FUNCTION__, __LINE__, #a " == " #b); \
        if (!ok_) { ++g_failed; qWarning().noquote() << "      got" << a_ << "\n      not" << b_; } \
    } while (0)

struct Case {
    const char* name;
    void (*run)();
    Case* next;
    static inline Case* first = nullptr;
    Case(const char* n, void (*f)()) : name(n), run(f), next(first) { first = this; }
};
#define CASE(name) static void name(); static Case case_##name(#name, name); static void name()

// ---------------------------------------------------------------- the made-up player and app

struct Film {
    bool has = false, loading = false, playing = false, buffering = false, recovering = false;
    bool seeking = false, ended = false, stream = false, video = true;
    double time = 0.0, duration = 0.0, speed = 1.0;
    QString path, title;
    QElapsedTimer since;       // runs while playing
    bool slowSeeks = false;    // seeks stay under way until filmLanded()
    bool autoplay = false;     // the real player starts what it opens; most cases here do not want that
    double seekTo = 0.0;
    QList<double> seeks;
    int plays = 0, pauses = 0, retries = 0;
    QString opened, remote;    // the last open() / openRemoteFile()
    double openedAt = -1.0;
    QStringList subtitles;
    QImage picture;
    double now() const { return time + (playing && since.isValid() ? since.elapsed() / 1000.0 * speed : 0.0); }
};
Film& film();
void filmLoaded(const QString& path, const QString& title, double duration, bool stream = false);
void filmClosed();
void filmLanded();
void filmBuffering(bool on);
void filmReload(bool start);
void filmFailed();

struct Told { // what the app was asked to do
    QStringList toasts, opened, shown, copied, notified, arguments;
    QString toastKind; // of the last one
};
Told& told();

QString dataDir();
QString scratch(const QString& name); // a path inside this case's own folder

// ---------------------------------------------------------------- other people in the room

struct OtherFilm : PlaybackController {
    double t = 0, sp = 1, dur = 7200;
    bool on = false;
    QElapsedTimer since;
    int seeks = 0;
    bool loadFile(const std::string&) override { return true; }
    void play() override { if (!on) { on = true; since.start(); } }
    void pause() override { t = currentTime(); on = false; }
    void seek(double x) override { t = x; since.start(); ++seeks; }
    void setSpeed(double s) override { t = currentTime(); since.start(); sp = s; }
    bool isPlaying() const override { return on; }
    double currentTime() const override { return t + (on ? since.elapsed() / 1000.0 * sp : 0.0); }
    double duration() const override { return dur; }
    double speed() const override { return sp; }
};

// A second SyncPlay 2, as far as the network can tell.
struct Friend {
    OtherFilm film;
    SyncSession core{&film};
    QStringList chat, senders, reactions, links, actions;
    std::vector<SyncSession::ChatMessage> messages;
    explicit Friend(const char* name);
    ~Friend();
    void join(int port, const QString& code);
    void host(int port);
    bool in() const { return core.hostOnline(); }
};

// An old SyncPlay or the Android app: plain JSON over a WebSocket.
struct OldApp {
    std::shared_ptr<rtc::WebSocket> ws;
    std::vector<std::string> got; // filled on the test's thread by pump()
    explicit OldApp(int port);
    ~OldApp();
    void join(const QString& code, const char* name);
    void say(const std::string& json);
    bool heard(const std::string& part);
private:
    std::mutex m_lock;
    std::vector<std::string> m_new;
};

// A cable that can be pulled: passes bytes on to a room's port.
class Cable : public QObject {
public:
    explicit Cable(int to);
    int port() const { return m_server.serverPort(); }
    void pull();
    void plugIn() { m_in = true; }
private:
    QTcpServer m_server;
    QList<QTcpSocket*> m_sockets;
    bool m_in = true;
};

int freePort();
// Runs the event loop and everybody's tick() until `until` holds. False = it never did.
bool pump(int ms, const std::function<bool()>& until = {});
