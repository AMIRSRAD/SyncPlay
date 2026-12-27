// The call as the UI sees it. Several people in one process, each with a Voice of their own, a
// pretend room between them and pretend sound devices. No sound, no window, no network.
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <functional>

#include <nlohmann/json.hpp>
#include <rtc/rtc.hpp>

#include "Settings.h"
#include "Voice.h"
#include "src/voice/voice_engine.h"
#include "sync/sync_session.h"
#include "voice_fakes.h"

static int g_failed = 0;
#define CHECK(cond) \
    do { const bool ok = (cond); std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", #cond); std::fflush(stdout); \
         if (!ok) ++g_failed; } while (0)

static bool until(const std::function<bool()>& f, int ms = 4000) {
    QElapsedTimer t;
    t.start();
    while (!f()) {
        if (t.elapsed() > ms) return false;
        QEventLoop loop;
        QTimer::singleShot(5, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return true;
}
static void wait(int ms) { until([] { return false; }, ms); }

struct Person;
struct Room {
    std::vector<Person*> people;
    void changed();
};

struct Person {
    Room& room;
    VoiceWorld::Person me;
    bool online = true, reconnecting = false;
    std::shared_ptr<FakeIo::State> io = std::make_shared<FakeIo::State>();
    std::vector<std::pair<bool, bool>> calls;
    int frames = 0, pcm = 0;
    QStringList speaking, toasts;
    double duck = 1.0;
    std::unique_ptr<Voice> voice;

    Person(Room& r, const char* pid, bool v2 = true) : room(r) {
        me.pid = v2 ? pid : "";
        me.v2 = v2;
        VoiceWorld w;
        w.inRoom = [this] { return !room.people.empty(); };
        w.reconnecting = [this] { return reconnecting; };
        w.roster = [this] {
            std::vector<VoiceWorld::Person> out;
            for (const auto* p : room.people)
                if (p == this || (online && p->online)) {
                    out.push_back(p->me);
                    out.back().self = p == this;
                }
            return out;
        };
        w.selfPid = [this] { return me.pid; };
        w.sendCall = [this](bool on, bool muted) { calls.emplace_back(on, muted); me.inCall = on; later([this] { room.changed(); }); };
        w.sendVoice = [this](const std::vector<uint8_t>& f) { ++frames; toOthers([this, f](Person* p) { p->voice->receive(QString::fromStdString(me.pid), QByteArray(reinterpret_cast<const char*>(f.data()), static_cast<qsizetype>(f.size()))); }); };
        w.sendLegacyCall = [this](bool on) { calls.emplace_back(on, false); };
        w.sendLegacyVoice = [this](const std::vector<uint8_t>& f) { pcm += f.size() == 1920; };
        w.speaking = [this](const QStringList& pids) { speaking = pids; };
        w.toast = [this](const QString& text, const QString&) { toasts << text; };
        w.duckFilm = [this](double f) { duck = f; };
        w.engine = [this] { return std::make_unique<VoiceEngine>(std::make_unique<FakeIo>(io)); };
        voice = std::make_unique<Voice>(std::move(w));
        room.people.push_back(this);
    }
    void later(std::function<void()> f) { QTimer::singleShot(0, voice.get(), std::move(f)); }
    void toOthers(std::function<void(Person*)> f) {
        for (auto* p : room.people)
            if (p != this && online && p->online) QTimer::singleShot(10, p->voice.get(), [f, p] { f(p); });
    }
    void talk() { io->micSound = speech(60, 3, 0.25f, false); }
};
void Room::changed() { for (auto* p : people) p->voice->roomChanged(); }

static void testGroup() {
    std::printf("== group call\n");
    Room room;
    Person sara(room, "sara");
    room.changed();
    CHECK(!sara.voice->available() && !sara.voice->why().isEmpty());
    std::printf("  \"%s\"\n", qPrintable(sara.voice->why()));
    sara.voice->start();
    CHECK(!sara.voice->active() && sara.toasts.size() == 1);

    Person nima(room, "nima"), leila(room, "leila");
    sara.talk();
    room.changed();
    CHECK(sara.voice->available() && sara.voice->why().isEmpty() && !sara.voice->someoneCalling());
    sara.voice->start();
    CHECK(sara.voice->active());
    CHECK(until([&] { return nima.voice->someoneCalling() && leila.voice->someoneCalling(); }));
    CHECK(!nima.voice->active() && nima.io->open == 0); // nobody's microphone opens by itself
    nima.voice->start();
    leila.voice->start();
    CHECK(until([&] { return nima.speaking.contains("sara") && leila.speaking.contains("sara") && sara.speaking.contains("sara"); }));
    CHECK(!nima.voice->someoneCalling());
    CHECK(until([&] { return nima.io->played > 10; }));
    CHECK(until([&] { return nima.duck < 0.5; }) && sara.duck == 1.0); // only friends' voices lower the film
    CHECK(sara.voice->talking() && sara.voice->level() > 0.0);

    sara.voice->setMuted(true);
    CHECK(until([&] { return !nima.speaking.contains("sara") && sara.calls.back() == std::pair(true, true); }));
    CHECK(until([&] { return nima.duck == 1.0; }));
    const int before = sara.frames;
    wait(200);
    CHECK(sara.frames == before);
    sara.voice->setMuted(false);
    CHECK(until([&] { return nima.speaking.contains("sara") && sara.calls.back() == std::pair(true, false); }));

    // Somebody comes later: told who is in the call.
    const size_t told = sara.calls.size();
    Person omid(room, "omid");
    room.changed();
    CHECK(until([&] { return sara.calls.size() > told && omid.voice->someoneCalling(); }));

    // The connection drops: nothing is sent or stored, the call waits, and goes on afterwards.
    sara.online = false;
    sara.reconnecting = true;
    room.changed();
    wait(100);
    const int offline = sara.frames;
    wait(250);
    CHECK(sara.voice->active() && sara.frames == offline && !sara.voice->available());
    std::printf("  \"%s\"\n", qPrintable(sara.voice->why()));
    sara.online = true;
    sara.reconnecting = false;
    room.changed();
    CHECK(until([&] { return sara.frames > offline + 5 && nima.speaking.contains("sara"); }));

    // No microphone: listening goes on, with one sentence.
    { std::lock_guard l(nima.io->mutex); nima.io->mics.clear(); nima.io->defaultMic.clear(); nima.io->dead["m1"] = true; }
    CHECK(until([&] { return !nima.voice->problem().isEmpty(); }));
    wait(1500);
    CHECK(nima.toasts.size() == 1 && nima.voice->active() && nima.speaking.contains("sara"));
    std::printf("  \"%s\"\n", qPrintable(nima.toasts.value(0)));

    // Leaving the room ends it at once.
    leila.voice->stop();
    CHECK(!leila.voice->active() && leila.calls.back().first == false);
    CHECK(until([&] { return leila.io->open == 0 && leila.voice->level() == 0.0 && leila.duck == 1.0; }));
    room.people.clear();
    sara.voice->roomChanged();
    nima.voice->roomChanged();
    CHECK(!sara.voice->active() && !nima.voice->active());
    CHECK(until([&] { return sara.io->open == 0 && nima.io->open == 0; }));
}

static void testLegacy() {
    std::printf("== call with a 1.x friend\n");
    Room room;
    Person sara(room, "sara");
    Person old(room, "old", false);
    sara.talk();
    room.changed();
    CHECK(sara.voice->available());
    old.me.inCall = true; // it called before this Voice existed
    Voice late([&] { VoiceWorld w; w.inRoom = [] { return true; }; w.reconnecting = [] { return false; };
        w.roster = [&] { auto self = sara.me; self.self = true; return std::vector{self, old.me}; }; w.engine = [] { return std::make_unique<VoiceEngine>(std::make_unique<FakeIo>(std::make_shared<FakeIo::State>())); };
        w.speaking = [](const QStringList&) {}; w.duckFilm = [](double) {}; w.toast = [](const QString&, const QString&) {}; return w; }());
    CHECK(late.someoneCalling());
    old.me.inCall = false;
    sara.voice->legacyCall(true);
    CHECK(sara.voice->someoneCalling() && !sara.voice->active());
    sara.voice->start();
    CHECK(until([&] { return sara.pcm > 10; }) && sara.frames == 0 && sara.calls == std::vector{std::pair(true, false)});
    const Samples s = speech(3, 5, 0.25f, false);
    for (int i = 0; i < 40; ++i) {
        const auto b = pcm(s, static_cast<size_t>(20000 + i * 480), 480);
        sara.voice->receiveLegacy(QByteArray(reinterpret_cast<const char*>(b.data()), 960));
        wait(5);
    }
    CHECK(until([&] { return sara.speaking.contains(QString()); }));
    sara.voice->legacyCall(false); // they hung up
    CHECK(!sara.voice->active() && sara.toasts.size() == 1);
    std::printf("  \"%s\"\n", qPrintable(sara.toasts.value(0)));

    // I call and hang up myself: 1.x ends its side without a word, so nobody is calling any more.
    sara.voice->legacyCall(true);
    sara.voice->start();
    sara.voice->stop();
    CHECK(!sara.voice->someoneCalling());
    sara.voice->start();
    CHECK(sara.voice->active());
    Person second(room, "old2", false);
    room.changed();
    CHECK(!sara.voice->active() && !sara.voice->available() && sara.toasts.size() == 2);
    std::printf("  \"%s\"\n  \"%s\"\n", qPrintable(sara.toasts.value(1)), qPrintable(sara.voice->why()));
    // A 2.x friend joins: now there is somebody to talk to.
    Person nima(room, "nima");
    room.changed();
    CHECK(sara.voice->available());
}

// The Android app looks like 1.x and never answers.
static void testNoAnswer() {
    std::printf("== a call that nobody answers\n");
    Room one, two, three;
    Person sara(one, "sara"), phone(one, "phone", false);
    Person nima(two, "nima"), old(two, "old", false);
    Person mina(three, "mina"), other(three, "other", false);
    for (Room* r : {&one, &two, &three}) r->changed();
    for (Person* p : {&sara, &nima, &mina}) p->voice->start();
    CHECK(until([&] { return !sara.calls.empty() && !nima.calls.empty() && !mina.calls.empty(); }));
    nima.voice->legacyCall(true); // answered
    mina.voice->stop();           // given up
    wait(8000);
    CHECK(sara.toasts.isEmpty());
    CHECK(until([&] { return sara.toasts.size() == 1; }, 4000) && sara.voice->active());
    std::printf("  \"%s\"\n", qPrintable(sara.toasts.value(0)));
    wait(500);
    CHECK(nima.toasts.isEmpty() && mina.toasts.isEmpty() && sara.toasts.size() == 1);
}

static void testPushToTalk() {
    std::printf("== push to talk\n");
    Room room;
    Person sara(room, "sara"), nima(room, "nima");
    sara.talk();
    room.changed();
    Settings::instance()->setPushToTalk(true);
    sara.voice->start();
    CHECK(sara.voice->muted());
    CHECK(until([&] { return !sara.calls.empty(); }));
    wait(300);
    CHECK(sara.frames == 0 && sara.calls.back() == std::pair(true, false)); // not shown as muted to the others
    sara.voice->pushToTalk(true);
    CHECK(!sara.voice->muted() && until([&] { return sara.frames > 10; }));
    const size_t messages = sara.calls.size();
    sara.voice->pushToTalk(false);
    CHECK(until([&] { return sara.voice->muted(); }, 400));
    wait(100);
    const int before = sara.frames;
    wait(200);
    CHECK(sara.frames == before && sara.calls.size() == messages);
    Settings::instance()->setPushToTalk(false);
    CHECK(!sara.voice->muted() && until([&] { return sara.frames > before; }));
}

static void testMeter() {
    std::printf("== microphone test and idle\n");
    Room room;
    Person sara(room, "sara"), nima(room, "nima");
    sara.talk();
    room.changed();
    int levels = 0;
    QObject::connect(sara.voice.get(), &Voice::levelChanged, [&] { ++levels; });
    wait(300);
    CHECK(levels == 0 && sara.io->opened == 0);
    (void)sara.voice->microphones();
    CHECK(until([&] { return !sara.voice->microphones().isEmpty(); }));
    sara.voice->setTesting(true);
    CHECK(until([&] { return sara.voice->level() > 0.02; }));
    levels = 0;
    wait(1000);
    std::printf("  %d level updates in a second\n", levels);
    CHECK(levels > 5 && levels <= 21);
    CHECK(sara.io->open == 1 && sara.frames == 0 && !sara.voice->talking());
    sara.voice->start(); // a call while the settings are open
    CHECK(until([&] { return sara.frames > 5; }) && sara.io->open == 3);
    sara.voice->stop();
    CHECK(until([&] { return sara.io->open == 1; }));
    sara.voice->setTesting(false);
    CHECK(until([&] { return sara.io->open == 0; }));
    wait(100);
    levels = 0;
    wait(300);
    CHECK(levels == 0 && sara.voice->level() == 0.0);

    // Nothing to play on and nothing to record with.
    { std::lock_guard l(sara.io->mutex); sara.io->mics.clear(); sara.io->speakers.clear(); sara.io->defaultMic.clear(); sara.io->defaultSpeaker.clear(); }
    sara.voice->start();
    CHECK(until([&] { return !sara.voice->active(); }) && sara.toasts.size() == 1);
    std::printf("  \"%s\"\n", qPrintable(sara.toasts.value(0)));
}

static void testStorm() {
    std::printf("== start/stop storm\n");
    Room room;
    Person sara(room, "sara"), nima(room, "nima");
    sara.talk();
    room.changed();
    QElapsedTimer t;
    qint64 slowest = 0;
    for (int i = 0; i < 200; ++i) {
        t.start();
        if (i % 2) sara.voice->stop(); else sara.voice->start();
        if (i % 7 == 0) sara.voice->setTesting(i % 14 == 0);
        slowest = std::max(slowest, t.elapsed());
        if (i % 9 == 0) wait(10);
    }
    sara.voice->setTesting(false);
    CHECK(!sara.voice->active() && until([&] { return sara.io->open == 0; }));
    std::printf("  slowest click %lld ms\n", static_cast<long long>(slowest));
    CHECK(slowest < 30); // the window never waits for a sound card
    sara.voice->start();
    CHECK(until([&] { return sara.frames > 5; }));
    CHECK(sara.calls.back().first);
}

// ---------- the real core and its server, on loopback ----------
struct NoFilm : PlaybackController {
    bool loadFile(const std::string&) override { return true; }
    void play() override {}
    void pause() override {}
    void seek(double) override {}
    void setSpeed(double) override {}
    bool isPlaying() const override { return false; }
    double currentTime() const override { return 0; }
    double duration() const override { return 0; }
    double speed() const override { return 1; }
};

struct RealPerson {
    NoFilm film;
    SyncSession core{&film};
    std::shared_ptr<FakeIo::State> io = std::make_shared<FakeIo::State>();
    QStringList speaking;
    int legacyBlocks = 0;
    std::unique_ptr<Voice> voice;
    QTimer clock;

    explicit RealPerson(const char* name) {
        core.setNickname(name);
        VoiceWorld w;
        w.inRoom = [this] { return !core.sessionCode().empty(); };
        w.reconnecting = [] { return false; };
        w.roster = [this] {
            std::vector<VoiceWorld::Person> people;
            for (const auto& e : core.roster()) people.push_back({e.pid, e.self, e.v2, e.away, e.inCall});
            return people;
        };
        w.selfPid = [this] { return core.selfPid(); };
        w.sendCall = [this](bool on, bool muted) { core.sendCall(on, muted); };
        w.sendVoice = [this](const std::vector<uint8_t>& f) { core.sendVoice(f); };
        w.sendLegacyCall = [this](bool on) { core.sendLegacyCall(on); };
        w.sendLegacyVoice = [this](const std::vector<uint8_t>& f) { core.sendLegacyVoice(f); };
        w.speaking = [this](const QStringList& pids) { speaking = pids; };
        w.toast = [](const QString&, const QString&) {};
        w.duckFilm = [](double) {};
        w.engine = [this] { return std::make_unique<VoiceEngine>(std::make_unique<FakeIo>(io)); };
        voice = std::make_unique<Voice>(std::move(w));
        SyncSession::Events e;
        e.roster = [this] { voice->roomChanged(); };
        e.voice = [this](const std::string& pid, const std::vector<uint8_t>& f) { voice->receive(QString::fromStdString(pid), bytes(f)); };
        e.legacyCall = [this](bool on) { voice->legacyCall(on); };
        e.legacyVoice = [this](const std::vector<uint8_t>& f) { ++legacyBlocks; voice->receiveLegacy(bytes(f)); };
        core.setEvents(std::move(e));
        QObject::connect(&clock, &QTimer::timeout, voice.get(), [this] { core.tick(); });
        clock.start(5);
    }
    static QByteArray bytes(const std::vector<uint8_t>& f) { return {reinterpret_cast<const char*>(f.data()), static_cast<qsizetype>(f.size())}; }
    QString pid() const { return QString::fromStdString(core.selfPid()); }
};

static int freePort() {
    QTcpServer s;
    std::mt19937 rng{std::random_device{}()};
    for (;;)
        if (const int p = std::uniform_int_distribution<int>(20000, 48000)(rng); s.listen(QHostAddress::LocalHost, static_cast<quint16>(p)))
            return p;
}

static void testRealRoom() {
    std::printf("== three people in a real room on loopback\n");
    const int port = freePort();
    const std::string url = "ws://127.0.0.1:" + std::to_string(port);
    RealPerson host("Host"), sara("Sara"), nima("Nima");
    host.core.setSignalingPort(port);
    host.core.startHostSession();
    CHECK(until([&] { return host.core.signalingState() == "Connected"; }, 8000));
    sara.core.joinSession(url, host.core.sessionCode());
    nima.core.joinSession(url, host.core.sessionCode());
    CHECK(until([&] { return host.voice->available() && sara.voice->available() && nima.core.roster().size() == 3 && sara.core.roster().size() == 3; }, 8000));
    sara.io->micSound = speech(60, 3, 0.25f, false);
    sara.voice->start();
    CHECK(until([&] { return host.voice->someoneCalling() && nima.voice->someoneCalling(); }));
    host.voice->start();
    nima.voice->start();
    CHECK(until([&] { return host.speaking.contains(sara.pid()) && nima.speaking.contains(sara.pid()); }));
    CHECK(!sara.pid().isEmpty() && !host.speaking.contains(host.pid()));
    host.io->micSound = speech(60, 9, 0.25f, false);
    CHECK(until([&] { return nima.speaking.contains(sara.pid()) && nima.speaking.contains(host.pid()); }));
    sara.voice->setMuted(true);
    CHECK(until([&] {
        for (const auto& e : nima.core.roster())
            if (e.pid == sara.core.selfPid()) return e.muted && !nima.speaking.contains(sara.pid());
        return false;
    }));
    nima.voice->stop();
    CHECK(until([&] {
        for (const auto& e : host.core.roster())
            if (e.pid == nima.core.selfPid()) return !e.inCall;
        return false;
    }));
}

static void testRealOldFriend() {
    std::printf("== a 1.x friend in a real room on loopback\n");
    const int port = freePort();
    RealPerson host("Host");
    host.core.setSignalingPort(port);
    host.core.startHostSession();
    CHECK(until([&] { return host.core.signalingState() == "Connected"; }, 8000));
    host.io->micSound = speech(60, 3, 0.25f, false);
    rtc::WebSocket old;
    std::atomic<int> starts{0}, stops{0}, frames{0}, wrong{0};
    old.onMessage([](rtc::binary) {}, [&](rtc::string s) {
        const auto j = nlohmann::json::parse(s, nullptr, false);
        if (!j.is_object()) return;
        const auto type = j.value("type", std::string());
        starts += type == "relay_voice_start"; stops += type == "relay_voice_stop";
        if (type == "relay_voice_frame") {
            ++frames;
            wrong += QByteArray::fromBase64(QByteArray::fromStdString(j.value("data", std::string()))).size() != 1920;
        }
    });
    old.open("ws://127.0.0.1:" + std::to_string(port));
    CHECK(until([&] { return old.isOpen(); }));
    old.send(nlohmann::json{{"type", "join"}, {"role", "guest"}, {"code", host.core.sessionCode()}, {"name", "Old"}}.dump());
    CHECK(until([&] { return host.voice->available(); }));
    old.send(std::string(R"({"type":"relay_voice_start"})"));
    CHECK(until([&] { return host.voice->someoneCalling(); }));
    host.voice->start();
    CHECK(until([&] { return starts == 1 && frames > 20; }) && wrong == 0);
    const Samples s = speech(3, 5, 0.25f, false);
    for (int i = 0; i < 60; ++i) {
        const auto b = pcm(s, static_cast<size_t>(20000 + i * 480), 480);
        const QByteArray raw(reinterpret_cast<const char*>(b.data()), 960);
        old.send(nlohmann::json{{"type", "relay_voice_frame"}, {"data", raw.toBase64().toStdString()}}.dump());
        wait(5);
    }
    CHECK(until([&] { return host.legacyBlocks >= 60 && host.speaking.contains(QString()); }));
    host.voice->stop();
    CHECK(until([&] { return stops == 1; }) && !host.voice->someoneCalling());
    old.close();
    until([&] { return old.isClosed(); }, 2000);
}

int main(int argc, char** argv) {
    QTemporaryDir data;
    qputenv("SYNCPLAY_TEST", "1");
    qputenv("SYNCPLAY_DATA_DIR", data.path().toUtf8());
    QCoreApplication app(argc, argv);
    QElapsedTimer t;
    t.start();
    testGroup();
    testLegacy();
    testNoAnswer();
    testPushToTalk();
    testMeter();
    testStorm();
    testRealRoom();
    testRealOldFriend();
    std::printf(g_failed ? "%d FAILED" : "all passed", g_failed);
    std::printf(" (%.1f s)\n", static_cast<double>(t.elapsed()) / 1000.0);
    return g_failed ? 1 : 0;
}
