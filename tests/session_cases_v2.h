// The 2.0 cases of session_tests.cpp, which includes this file once. Loopback only.
#pragma once

#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>

#include <nlohmann/json.hpp>

#include "core/sha1.h"
#include "network/room_code.h"
#include "src/session/RemoteFile.h"

using nlohmann::json;

static double ms() { return SteadyNowMs(); }

// A player whose film really runs, in steps of a video frame, and whose seeks take time.
struct LivePlayer : PlaybackController {
    double base = 0, sp = 1, dur = 7200, since = ms(), busyUntil = 0, seekTakes = 80;
    bool on = false;
    int seeks = 0, speeds = 0;
    double exact() const { return on && ms() > busyUntil ? base + (ms() - std::max(since, busyUntil)) / 1000 * sp : base; }
    void settle() { base = exact(); since = ms(); }
    bool loadFile(const std::string&) override { return true; }
    void play() override { settle(); on = true; }
    void pause() override { settle(); on = false; }
    void seek(double x) override { base = x; since = ms(); busyUntil = ms() + seekTakes; ++seeks; }
    void setSpeed(double s) override { settle(); speeds += s != sp; sp = s; }
    bool isPlaying() const override { return on; }
    double currentTime() const override { return std::floor(exact() * 24) / 24; }
    double duration() const override { return dur; }
    double speed() const override { return sp; }
    bool isSeeking() const override { return ms() < busyUntil; }
};

// A session that writes down what it is told.
template <class Player = FakePlayer>
struct Person {
    Player p;
    SyncSession s{&p};
    std::vector<SyncSession::ChatMessage> chats;
    std::vector<std::string> log;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> voice;
    std::vector<std::vector<uint8_t>> pcm;

    explicit Person(const std::string& name) {
        s.setNickname(name);
        s.setLocalFileInfo(100, 7200, "abc");
        SyncSession::Events e;
        const auto say = [this](const std::string& line) { log.push_back(line); };
        e.chat = [this](const SyncSession::ChatMessage& m) { chats.push_back(m); };
        e.chatReaction = [this, say](const std::string& id, const std::string& emoji, bool on, const std::string& pid) {
            say("react " + id + " " + emoji + (on ? " on " : " off ") + pid);
        };
        e.typing = [say](const std::string& pid, bool on) { say("typing " + pid + (on ? " on" : " off")); };
        e.seen = [say](const std::string& pid, const std::string& id) { say("seen " + pid + " " + id); };
        e.reaction = [say](const std::string& pid, const std::string& emoji) { say("emoji " + pid + " " + emoji); };
        e.action = [say](const std::string& name, const std::string& action, double v) {
            say("action " + name + " " + action + " " + std::to_string(static_cast<int>(std::lround(v))));
        };
        e.countdown = [say](double left) { say(left > 0 ? "count" : "count off"); };
        e.voice = [this](const std::string& pid, const std::vector<uint8_t>& f) { voice.push_back({pid, f}); };
        e.legacyCall = [say](bool on) { say(on ? "old call on" : "old call off"); };
        e.legacyVoice = [this](const std::vector<uint8_t>& d) { pcm.push_back(d); };
        e.hostMedia = [say] { say("media"); };
        e.waitingFor = [say](const std::string& name, int left) {
            say(name.empty() ? "wait over" : left > 0 ? "wait " + name : "gave up " + name);
        };
        s.setEvents(e);
    }
    bool saw(const std::string& line) const { return std::find(log.begin(), log.end(), line) != log.end(); }
    int count(const std::string& start) const {
        return static_cast<int>(std::count_if(log.begin(), log.end(), [&](const auto& l) { return l.rfind(start, 0) == 0; }));
    }
    std::optional<SyncSession::RosterEntry> sees(const std::string& name) const {
        for (const auto& e : s.roster())
            if (e.name == name) return e;
        return {};
    }
};

// A 1.3.2 guest: raw JSON over a plain socket.
struct OldGuest {
    std::shared_ptr<rtc::WebSocket> ws = std::make_shared<rtc::WebSocket>();
    std::mutex mutex;
    std::vector<json> got;
    std::atomic<int> binaries{0};
    OldGuest(const Sessions& all, int port, const std::string& code, const std::string& name) {
        ws->onMessage([this](rtc::binary) { ++binaries; }, [this](rtc::string text) {
            std::lock_guard lock(mutex);
            got.push_back(json::parse(text, nullptr, false));
        });
        ws->open(url(port));
        pump(all, 3s, [&] { return ws->isOpen(); });
        ws->send(joinMsg("guest", code, name));
        CHECK(pump(all, 3s, [&] { return has("peer_update"); }));
    }
    ~OldGuest() { ws->resetCallbacks(); ws->close(); }
    void send(const json& j) { ws->send(j.dump()); }
    json last(const std::string& type) {
        std::lock_guard lock(mutex);
        for (auto it = got.rbegin(); it != got.rend(); ++it)
            if (it->value("type", "") == type) return *it;
        return {};
    }
    bool has(const std::string& type) { return !last(type).is_null(); }
    std::set<std::string> types() {
        std::lock_guard lock(mutex);
        std::set<std::string> out;
        for (const auto& j : got) out.insert(j.value("type", ""));
        return out;
    }
};

// A network that is slow, uneven, cut off, or silently dead. Sits between a guest and a host.
struct NoisyRoad {
    struct Pipe {
        SOCKET from, to;
        std::mutex mutex;
        std::condition_variable wake;
        std::deque<std::pair<double, std::string>> data;
        bool done = false;
    };
    std::atomic<double> delay, jitter;
    std::atomic<bool> frozen{false}, refuse{false}, stopping{false};
    int target, here;
    SOCKET server;
    std::mutex mutex;
    std::vector<SOCKET> sockets;
    std::vector<std::thread> threads;

    NoisyRoad(int target, double delayMs, double jitterMs) : delay(delayMs), jitter(jitterMs), target(target) {
        server = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        bind(server, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        int size = sizeof(addr);
        getsockname(server, reinterpret_cast<sockaddr*>(&addr), &size);
        here = ntohs(addr.sin_port);
        listen(server, 16);
        threads.emplace_back([this] {
            for (;;) {
                const SOCKET in = accept(server, nullptr, nullptr);
                if (in == INVALID_SOCKET) return;
                if (refuse) { closesocket(in); continue; }
                const SOCKET out = socket(AF_INET, SOCK_STREAM, 0);
                sockaddr_in to{};
                to.sin_family = AF_INET;
                to.sin_port = htons(static_cast<u_short>(this->target));
                inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
                if (connect(out, reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0) {
                    closesocket(in);
                    closesocket(out);
                    continue;
                }
                int on = 1;
                setsockopt(in, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&on), sizeof(on));
                setsockopt(out, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&on), sizeof(on));
                std::lock_guard lock(mutex);
                sockets.push_back(in);
                sockets.push_back(out);
                carry(in, out);
                carry(out, in);
            }
        });
    }
    void carry(SOCKET from, SOCKET to) {
        const auto pipe = std::make_shared<Pipe>();
        pipe->from = from;
        pipe->to = to;
        threads.emplace_back([this, pipe] {
            std::mt19937 rng{std::random_device{}()};
            double due = 0;
            std::vector<char> buf(64 * 1024);
            for (;;) {
                const int n = recv(pipe->from, buf.data(), static_cast<int>(buf.size()), 0);
                std::unique_lock lock(pipe->mutex);
                if (n <= 0) {
                    pipe->done = true;
                    pipe->wake.notify_all();
                    return;
                }
                due = std::max(due, ms() + delay + jitter * std::uniform_real_distribution<>(0, 1)(rng));
                pipe->data.push_back({due, std::string(buf.data(), n)});
                pipe->wake.notify_all();
                pipe->wake.wait(lock, [&] { return pipe->data.size() < 64 || stopping; }); // back-pressure
            }
        });
        threads.emplace_back([this, pipe] {
            std::unique_lock lock(pipe->mutex);
            while (!stopping) {
                pipe->wake.wait_for(lock, 50ms, [&] { return pipe->done || !pipe->data.empty(); });
                if (pipe->data.empty()) {
                    if (pipe->done) break;
                    continue;
                }
                const double left = pipe->data.front().first - ms();
                if (frozen || left > 0) {
                    lock.unlock();
                    std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(frozen ? 5.0 : left));
                    lock.lock();
                    continue;
                }
                const std::string piece = std::move(pipe->data.front().second);
                pipe->data.pop_front();
                pipe->wake.notify_all();
                lock.unlock();
                send(pipe->to, piece.data(), static_cast<int>(piece.size()), 0);
                lock.lock();
            }
            shutdown(pipe->to, SD_BOTH);
        });
    }
    void cut() {
        std::lock_guard lock(mutex);
        for (const SOCKET s : sockets) shutdown(s, SD_BOTH);
    }
    ~NoisyRoad() {
        stopping = true;
        closesocket(server);
        cut();
        // The accept thread is first and adds no more once it has ended.
        for (size_t i = 0; i < threads.size(); ++i) threads[i].join();
        for (const SOCKET s : sockets) closesocket(s);
    }
};

static void openRoom(SyncSession& h, int port) {
    h.setSignalingPort(port);
    h.startHostSession();
    pump({&h}, 3s, [&] { return h.signalingState() == "Connected"; });
}
static void enter(const Sessions& all, SyncSession& g, int port, const std::string& code) {
    g.joinSession(url(port), code);
    pump(all, 5s, [&] { return g.hostOnline(); });
}

// Everything people say and do, between two 2.x guests, a 2.x host and a 1.x guest.
static void people() {
    Person h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    openRoom(h.s, port(1));
    CHECK(h.s.sessionCode().size() == 8 && h.s.displayCode()[4] == '-');
    enter(all, a.s, port(1), h.s.displayCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    CHECK(pump(all, 3s, [&] { return h.s.encrypted() && a.s.encrypted() && a.s.via() == "lan"; }));
    OldGuest x(all, port(1), h.s.sessionCode(), "X");
    CHECK(pump(all, 3s, [&] { return a.s.roster().size() == 4 && h.s.roster().size() == 4; }));
    CHECK(!h.s.encrypted());
    std::set<std::string> pids;
    for (const auto& e : h.s.roster()) pids.insert(e.pid);
    CHECK(pids.size() == 4 && a.sees("H")->host && a.sees("A")->self && !a.sees("X")->v2 && a.sees("B")->v2);
    CHECK(a.sees("B")->pid == b.s.selfPid() && h.sees("A")->pid == a.s.selfPid());

    // A 1.x guest gets the very same peer_update as from a 1.x host.
    std::set<std::string> keys;
    const json update = x.last("peer_update");
    for (const auto& [key, value] : update.items()) keys.insert(key);
    CHECK((keys == std::set<std::string>{"type", "host", "guests", "names", "hostName"}));

    SyncSession::ChatMessage m;
    m.text = "look at this";
    m.film = 12.5;
    m.replyId = "1";
    m.replySender = "B";
    m.replyText = "what?";
    CHECK(a.s.sendChat(m));
    CHECK(pump(all, 3s, [&] { return h.chats.size() == 1 && b.chats.size() == 1 && x.has("chat"); }));
    CHECK(b.chats[0].sender == "A" && b.chats[0].pid == a.s.selfPid() && b.chats[0].film == 12.5 &&
          b.chats[0].replyId == "1" && b.chats[0].replyText == "what?" && !b.chats[0].id.empty());
    CHECK(x.last("chat")["text"] == "look at this" && x.last("chat")["sender"] == "A");
    x.send({{"type", "chat"}, {"text", "I am the host"}, {"sender", "H"}, {"id", "x1"}, {"pid", h.s.selfPid()}});
    CHECK(pump(all, 3s, [&] { return b.chats.size() == 2; }));
    CHECK(b.chats[1].sender == "X" && b.chats[1].pid == a.sees("X")->pid);
    x.send({{"type", "chat"}, {"text", "Old: hello"}}); // before names were sent on their own
    CHECK(pump(all, 3s, [&] { return b.chats.size() == 3; }));

    const std::string pidA = a.s.selfPid();
    a.s.sendChatReaction("x1", "\xF0\x9F\x91\x8D", true);
    a.s.sendTyping(true);
    a.s.sendSeen("x1");
    a.s.sendReaction("\xE2\x9D\xA4");
    a.s.setPresence(true, "same");
    a.s.sendCall(true, false);
    b.s.sendCall(true, true);
    CHECK(pump(all, 3s, [&] {
        return b.saw("react x1 \xF0\x9F\x91\x8D on " + pidA) && h.saw("typing " + pidA + " on") &&
               h.saw("seen " + pidA + " x1") && b.saw("emoji " + pidA + " \xE2\x9D\xA4") && x.has("reaction") &&
               h.sees("A")->ready && h.sees("A")->file == "same" && h.sees("A")->inCall && h.sees("B")->muted;
    }));
    CHECK(pump(all, 3s, [&] { return b.sees("H")->pingMs >= 0 && b.sees("A")->pingMs >= 0; }));
    // Voice reaches those in the call, stamped with who really speaks.
    a.s.sendVoice({0, 1, 9, 8, 7});
    CHECK(pump(all, 3s, [&] { return b.voice.size() == 1; }));
    CHECK(b.voice[0].first == pidA && b.voice[0].second == (std::vector<uint8_t>{0, 1, 9, 8, 7}));
    h.s.sendVoice({0, 1, 9, 8, 7}); // the host is not in the call
    pump(all, 200ms);
    CHECK(b.voice.size() == 1 && h.voice.empty() && x.binaries == 0);
    SyncSession::ChatMessage picture;
    picture.imageShareId = "abc";
    a.s.sendChat(picture);
    CHECK(pump(all, 3s, [&] { return b.chats.size() == 4 && b.chats[3].imageShareId == "abc"; }));

    // Someone who comes later knows who is ready and in the call.
    Person c("C");
    Sessions more = all;
    more.push_back(&c.s);
    enter(more, c.s, port(1), h.s.sessionCode());
    CHECK(pump(more, 3s, [&] { return c.sees("A") && c.sees("A")->ready && c.sees("A")->inCall; }));
    c.s.disconnectSession();
    CHECK(pump(more, 3s, [&] { return !h.sees("C"); })); // left on purpose: not "away"

    // Nothing a 1.x app does not know.
    for (const auto& type : x.types())
        CHECK((std::set<std::string>{"peer_update", "chat", "reaction", "state", "file"}.contains(type)));
    CHECK(x.last("chat")["text"] != "");
}

// Who did it: told to everyone else, never to the one who did.
static void who_did_it() {
    Person h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    h.p.playing = true;
    h.p.t = 100;
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return a.p.playing && b.p.playing; }));
    pump(all, 300ms);
    h.log.clear(); a.log.clear(); b.log.clear();
    a.s.requestPause();
    CHECK(pump(all, 3s, [&] { return !b.p.playing && !a.p.playing && !h.p.playing; }));
    CHECK(h.saw("action A pause 0") && b.saw("action A pause 0") && a.count("action") == 0);
    a.s.requestSeek(500);
    CHECK(pump(all, 3s, [&] { return h.p.t == 500; }));
    h.s.notifyLocalAction(); // as the app does when the seek has landed
    CHECK(pump(all, 3s, [&] { return b.p.t == 500 && a.p.t == 500; }));
    CHECK(b.saw("action A seek 500") && h.saw("action A seek 500") && a.count("action") == 0);
    h.p.playing = true;
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return b.saw("action H play 0") && a.saw("action H play 0"); }));
    CHECK(h.count("action H") == 0);
    b.s.requestSpeed(1.5);
    CHECK(pump(all, 3s, [&] { return a.count("action B speed") == 1 && a.p.sp >= 1.4; }));

    CHECK(a.s.guestControlAllowed());
    h.s.setAllowGuestControl(false);
    CHECK(pump(all, 3s, [&] { return !a.s.guestControlAllowed(); }));
    a.s.requestPause();
    pump(all, 300ms);
    CHECK(h.p.playing);

    // The film: its name, and that it was closed. 1.x guests never hear of an empty one.
    OldGuest x(all, port(1), h.s.sessionCode(), "X");
    h.s.setLocalMedia("", "My film", 100, 7200, "abc");
    CHECK(pump(all, 3s, [&] { return a.s.hostMedia().title == "My film" && a.s.fileVerified(); }));
    a.log.clear();
    h.s.setLocalMedia("", "", 0, 0, "");
    CHECK(pump(all, 3s, [&] { return a.s.hostMedia().size == 0 && a.saw("media"); }));
    CHECK(!a.s.fileVerified() && h.s.hostMedia().size == 0);
    pump(all, 200ms);
    CHECK(x.last("file")["size"] == 100);
}

// A 1.3.2 host, played with raw JSON.
struct OldHost {
    std::unique_ptr<rtc::WebSocketServer> server;
    std::mutex mutex;
    std::shared_ptr<rtc::WebSocket> guest;
    std::vector<json> got;
    explicit OldHost(int port) {
        rtc::WebSocketServer::Configuration config;
        config.port = static_cast<uint16_t>(port);
        config.bindAddress = "127.0.0.1";
        server = std::make_unique<rtc::WebSocketServer>(config);
        server->onClient([this](std::shared_ptr<rtc::WebSocket> ws) {
            { std::lock_guard lock(mutex); guest = ws; }
            ws->onMessage({}, [this, raw = ws.get()](rtc::string text) {
                json j = json::parse(text, nullptr, false);
                { std::lock_guard lock(mutex); got.push_back(j); }
                const std::string type = j.value("type", "");
                if (type == "ping") {
                    j["type"] = "pong";
                    raw->send(j.dump());
                } else if (type == "join") {
                    raw->send(json{{"type", "peer_update"}, {"host", true}, {"guests", 1}, {"names", {j.value("name", "")}},
                                   {"hostName", "Old"}}.dump());
                }
            });
        });
    }
    void send(const json& j) { std::lock_guard lock(mutex); guest->send(j.dump()); }
    int count(const std::string& type) {
        std::lock_guard lock(mutex);
        return static_cast<int>(std::count_if(got.begin(), got.end(), [&](const json& j) { return j.value("type", "") == type; }));
    }
    json first(const std::string& type) {
        std::lock_guard lock(mutex);
        for (const auto& j : got) if (j.value("type", "") == type) return j;
        return {};
    }
};

static void old_host() {
    OldHost h(port(1));
    Person g("G");
    const double start = ms();
    enter({&g.s}, g.s, port(1), "ABC234");
    CHECK(g.s.hostOnline() && !g.s.encrypted());
    std::printf("      joined after %.0f ms\n", ms() - start);
    CHECK(ms() - start < 1500);
    CHECK(h.first("join")["code"] == "ABC234" && h.first("join")["role"] == "guest" && h.first("join")["name"] == "G");
    const auto roster = g.s.roster();
    CHECK(roster.size() == 2 && roster[0].name == "Old" && roster[0].host && !roster[0].v2 && roster[1].self);
    h.send({{"type", "file"}, {"size", 100}, {"duration", 7200.0}, {"hash", "abc"}});
    h.send({{"type", "state"}, {"timestamp", 50.0}, {"playing", true}, {"speed", 1.0}, {"seq", 1}, {"lat", 0.01}});
    CHECK(pump({&g.s}, 3s, [&] { return g.p.playing && g.p.t > 49.9 && g.s.fileVerified(); }));
    h.send({{"type", "state"}, {"timestamp", 51.0}, {"playing", false}, {"speed", 1.0}, {"seq", 2}});
    CHECK(pump({&g.s}, 3s, [&] { return !g.p.playing && g.p.t == 51.0; }));
    CHECK(g.saw("action Old pause 0"));
    g.s.requestPlay();
    CHECK(pump({&g.s}, 3s, [&] { return h.count("intent") == 1; }));
    h.send({{"type", "state"}, {"timestamp", 51.0}, {"playing", true}, {"speed", 1.0}, {"seq", 3}});
    CHECK(pump({&g.s}, 3s, [&] { return g.p.playing; }));
    CHECK(g.count("action Old play") == 0); // we asked for that ourselves
    h.send({{"type", "chat"}, {"text", "hi"}, {"sender", "Old"}, {"id", "1"}});
    CHECK(pump({&g.s}, 3s, [&] { return g.chats.size() == 1 && g.chats[0].sender == "Old"; }));
    SyncSession::ChatMessage m;
    m.text = "hello";
    CHECK(g.s.sendChat(m));
    g.s.sendTyping(true);
    g.s.sendSeen("1");
    g.s.sendCall(true, false);
    g.s.setPresence(true, "same");
    g.s.sendVoice({0, 1, 2, 3});
    h.send({{"type", "relay_voice_start"}});
    h.send({{"type", "relay_voice_frame"}, {"data", "AQIDBA=="}});
    CHECK(pump({&g.s}, 3s, [&] { return g.saw("old call on") && g.pcm.size() == 1; }));
    CHECK(g.pcm[0] == (std::vector<uint8_t>{1, 2, 3, 4}));
    g.s.sendLegacyCall(true);
    g.s.sendLegacyVoice({5, 6});
    CHECK(pump({&g.s}, 3s, [&] { return h.count("relay_voice_frame") == 1 && h.count("chat") == 1; }));
    pump({&g.s}, 200ms);
    CHECK(h.first("chat")["text"] == "hello" && h.first("chat")["sender"] == "G");
    for (const char* type : {"typing", "seen", "call", "presence", "chat_react", "leave"})
        CHECK(h.count(type) == 0);

    // An invite of a 2.x room is never used without encryption.
    auto target = SyncSession::parseJoinText("syncplay://join?code=ABCD2345&v=2&url=" + url(port(1)));
    CHECK(target.requireV2 && target.addresses.size() == 1);
    g.s.joinTarget(target);
    CHECK(pump({&g.s}, 15s, [&] { return !g.s.sessionActive(); }));
    CHECK(h.count("join") == 1 && !g.s.lastErrorReason().empty());
}

// A 1.3.2 guest with a 2.x host and another 2.x guest: playback, control, voice and files.
static void old_guest() {
    Person<LivePlayer> h("H");
    Person b("B");
    const Sessions all{&h.s, &b.s};
    SyncSession::SessionOptions o;
    o.waitForEveryone = true;
    h.s.setOptions(o);
    openRoom(h.s, port(1));
    OldGuest x(all, port(1), h.s.sessionCode(), "Old");
    // Alone with the host: the 1.x voice call, as raw sound.
    x.send({{"type", "relay_voice_start"}});
    x.send({{"type", "relay_voice_frame"}, {"data", "AQIDBA=="}});
    CHECK(pump(all, 3s, [&] { return h.saw("old call on") && h.pcm.size() == 1; }));
    CHECK(h.pcm[0] == (std::vector<uint8_t>{1, 2, 3, 4}));
    h.s.sendLegacyCall(true);
    h.s.sendLegacyVoice({5, 6});
    CHECK(pump(all, 3s, [&] { return x.has("relay_voice_start") && x.has("relay_voice_frame"); }));
    CHECK(x.last("relay_voice_frame")["data"] == "BQY=");
    x.send({{"type", "relay_voice_stop"}});
    CHECK(pump(all, 3s, [&] { return h.saw("old call off"); }));

    enter(all, b.s, port(1), h.s.sessionCode());
    CHECK(pump(all, 3s, [&] { return x.last("peer_update")["guests"] == 2; }));
    x.send({{"type", "relay_voice_frame"}, {"data", "AQIDBA=="}}); // not with three people
    pump(all, 200ms);
    CHECK(h.pcm.size() == 1);
    h.p.base = 100;
    h.p.play();
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return x.last("state").value("playing", false); }));
    const json state = x.last("state");
    CHECK(state["timestamp"].is_number() && state["speed"] == 1.0 && state["seq"].is_number_unsigned() &&
          state["lat"].is_number() && state["lat"] < 0.5 && std::abs(state["timestamp"].get<double>() - 100) < 1);
    x.send({{"type", "intent"}, {"action", "pause"}, {"value", 0.0}});
    CHECK(pump(all, 3s, [&] { return !h.p.on && !x.last("state").value("playing", true); }));
    CHECK(pump(all, 3s, [&] { return h.saw("action Old pause 0") && b.saw("action Old pause 0"); }));
    x.send({{"type", "intent"}, {"action", "play"}, {"value", 0.0}});
    CHECK(pump(all, 3s, [&] { return h.p.on && x.last("state").value("playing", false); }));

    // Nobody waits for a 1.x guest, but when all wait for somebody it stops with them.
    x.send({{"type", "buffering"}, {"sender", "Old"}, {"active", true}});
    pump(all, 1500ms);
    CHECK(h.p.on);
    x.send({{"type", "buffering"}, {"sender", "Old"}, {"active", false}});
    b.s.setLocalBuffering(true);
    CHECK(pump(all, 4s, [&] { return !x.last("state").value("playing", true); }));
    b.s.setLocalBuffering(false);
    CHECK(pump(all, 4s, [&] { return x.last("state").value("playing", false); }));
    // A countdown: it waits, and starts with the others.
    h.s.startCountdown(1);
    CHECK(pump(all, 900ms, [&] { return !x.last("state").value("playing", true); }));
    CHECK(pump(all, 3s, [&] { return x.last("state").value("playing", false); }));

    // Files, both ways, in the pieces 1.x knows.
    x.send({{"type", "share_meta"}, {"id", "f1"}, {"name", "note.txt"}, {"size", 5}, {"totalChunks", 1}, {"sender", "Old"}});
    x.send({{"type", "share_chunk"}, {"id", "f1"}, {"index", 0}, {"data", "aGVsbG8="}});
    x.send({{"type", "share_done"}, {"id", "f1"}, {"sha1", "aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d"}});
    std::string saved;
    b.s.setShareProgressCallback([&](const std::string&, const std::string&, const std::string&, const std::string& path,
                                     int64_t, int64_t, bool, bool done, bool) { if (done) saved = path; });
    CHECK(pump(all, 3s, [&] { return !b.s.pendingShareOffers().empty(); }));
    b.s.acceptShare("f1", Utf8FromPath(fs::absolute("got")));
    CHECK(pump(all, 3s, [&] { return !saved.empty(); }) && slurp(PathFromUtf8(saved)) == "hello");
    { std::ofstream f("two.bin", std::ios::binary); f << std::string(100000, 'x'); }
    CHECK(b.s.sendSharedFile("two.bin"));
    CHECK(pump(all, 5s, [&] { return x.has("share_done"); }));
    CHECK(x.last("share_meta")["size"] == 100000 && x.last("share_chunk")["index"] == x.last("share_meta")["totalChunks"].get<int>() - 1);
    CHECK(x.binaries == 0);
    // The host closes the room: it hears so too, and need not try again and again.
    CHECK(!x.has("join_error"));
    h.s.endSession();
    CHECK(pump(all, 2s, [&] { return x.last("join_error").value("reason", "") == "closed" && x.ws->isClosed(); }));
}

// Rooms on this network: found, knocked at, let in, sent away.
static void knocks() {
    Person h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    const std::string title = "Film " + std::to_string(GetCurrentProcessId());
    SyncSession::SessionOptions o;
    o.mediaTitle = title;
    h.s.setOptions(o);
    openRoom(h.s, port(1));
    std::optional<SyncSession::NearbyRoom> room;
    a.s.startLanDiscovery();
    CHECK(pump(all, 8s, [&] {
        for (const auto& r : a.s.nearbyRooms()) if (r.title == title) room = r;
        return room.has_value();
    }));
    if (!room) return;
    CHECK(room->people == 1);
    a.s.knock(*room);
    CHECK(pump(all, 5s, [&] { return h.s.pendingKnocks().size() == 1; }));
    CHECK(h.s.pendingKnocks()[0].name == "A" && !a.s.hostOnline() && a.s.sessionActive());
    a.s.sendReaction("x"); // not in yet: nothing gets through
    pump(all, 300ms);
    CHECK(h.count("emoji") == 0);
    h.s.answerKnock(h.s.pendingKnocks()[0].pid, true);
    CHECK(pump(all, 3s, [&] { return a.s.hostOnline() && h.s.guestCount() == 1; }));
    CHECK(h.s.pendingKnocks().empty() && a.s.sessionCode() == h.s.sessionCode() && a.s.encrypted());

    b.s.knock(*room);
    CHECK(pump(all, 5s, [&] { return h.s.pendingKnocks().size() == 1; }));
    h.s.answerKnock(h.s.pendingKnocks()[0].pid, false);
    CHECK(pump(all, 3s, [&] { return !b.s.sessionActive(); }));
    CHECK(b.s.lastErrorReason() == "declined" && !b.s.hintText().empty());

    h.s.removePeer(h.sees("A")->pid);
    CHECK(pump(all, 3s, [&] { return !a.s.sessionActive() && h.s.guestCount() == 0; }));
    CHECK(a.s.lastErrorReason() == "removed");
    a.s.joinSession(url(port(1)), h.s.sessionCode()); // the code does not help
    CHECK(pump(all, 5s, [&] { return !a.s.sessionActive(); }));
    CHECK(a.s.lastErrorReason() == "removed");

    o.announceOnLan = false;
    h.s.setOptions(o);
    CHECK(h.s.reach()[0].state == "off");
    b.s.knock(*room);
    CHECK(pump(all, 10s, [&] { return !b.s.sessionActive(); }));
    CHECK(h.s.pendingKnocks().empty());
}

// A host who closes the room says so: the guests stop at once instead of waiting for the host.
static void host_closes() {
    Person h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    openRoom(h.s, port(1));
    a.s.joinSession(url(port(1)), h.s.sessionCode());
    b.s.joinTarget(SyncSession::parseJoinText(ToLower(h.s.displayCode()))); // the code alone
    CHECK(pump(all, 15s, [&] { return a.s.hostOnline() && b.s.hostOnline(); }));
    h.s.endSession();
    CHECK(pump(all, 2s, [&] { return !a.s.sessionActive() && !b.s.sessionActive(); }));
    CHECK(a.s.lastErrorReason() == "closed" && b.s.lastErrorReason() == "closed");
    CHECK(!a.s.hintText().empty());

    // Without the goodbye (a crash, a restart) they wait, and find the room again.
    openRoom(h.s, port(1));
    a.s.joinSession(url(port(1)), h.s.sessionCode());
    CHECK(pump(all, 5s, [&] { return a.s.hostOnline(); }));
    h.s.disconnectSession();
    pump(all, 1500ms);
    CHECK(a.s.sessionActive() && a.s.signalingState() != "Connected");
}

// Only the code: over the (local stand-in for the) internet, and on this network.
static void code_only() {
    std::string body(700000, 0);
    for (size_t i = 0; i < body.size(); ++i) body[i] = static_cast<char>(i * 7 + i / 1000);
    std::ofstream("small.bin", std::ios::binary) << body;
    Person h("H"), a("A"), b("B"), c("C");
    const Sessions all{&h.s, &a.s, &b.s, &c.s};
    SyncSession::SessionOptions o;
    o.announceOnLan = false;
    h.s.setOptions(o);
    h.s.setSessionPassword("popcorn night");
    openRoom(h.s, port(1));
    CHECK(pump(all, 10s, [&] { return h.s.reach().size() == 3 && h.s.reach()[2].state == "ready"; }));
    std::string typed = ToLower(h.s.displayCode());
    a.s.joinTarget(SyncSession::parseJoinText(" " + typed + "\n"));
    CHECK(pump(all, 15s, [&] { return a.s.hostOnline(); }));
    CHECK(a.s.via() == "internet" && a.s.encrypted());
    CHECK(!SyncSession::parseJoinText("Popcorn Night").internet); // passwords: this network only
    b.s.joinTarget(SyncSession::parseJoinText(h.s.displayCode()));
    CHECK(pump(all, 15s, [&] { return b.s.hostOnline(); }));
    SyncSession::ChatMessage m;
    m.text = std::string(5000, 'x');
    a.s.sendChat(m);
    CHECK(pump(all, 5s, [&] { return b.chats.size() == 1 && b.chats[0].text == m.text; }));
    // A file through the data channels.
    std::string saved;
    b.s.setShareProgressCallback([&](const std::string&, const std::string&, const std::string&, const std::string& path,
                                     int64_t, int64_t, bool, bool done, bool) { if (done) saved = path; });
    CHECK(a.s.sendSharedFile("small.bin"));
    CHECK(pump(all, 10s, [&] { return !b.s.pendingShareOffers().empty(); }));
    CHECK(b.s.pendingShareOffers()[0].pid == a.s.selfPid());
    b.s.acceptShare(b.s.pendingShareOffers()[0].id, Utf8FromPath(fs::absolute("pictures")));
    CHECK(pump(all, 15s, [&] { return !saved.empty(); }));
    CHECK(slurp(PathFromUtf8(saved)) == body && PathFromUtf8(saved).parent_path().filename() == "pictures");

    // Without the internet: found next door.
    o.announceOnLan = true;
    o.internet = false;
    h.s.setOptions(o);
    c.s.setOptions(o);
    c.s.joinTarget(SyncSession::parseJoinText(h.s.sessionCode()));
    CHECK(pump(all, 10s, [&] { return c.s.hostOnline(); }));
    CHECK(c.s.via() == "lan" && c.s.encrypted());
    a.s.setOptions(o);
    a.s.joinTarget(SyncSession::parseJoinText("WRNG-2345"));
    CHECK(pump(all, 15s, [&] { return !a.s.sessionActive(); }));
    CHECK(a.s.lastErrorReason() == "no_host");
}

static void join_text() {
    const auto p = [](const std::string& t) { return SyncSession::parseJoinText(t); };
    for (const char* t : {"K7M2QX4P", "k7m2-qx4p", " K7M2 QX4P\n", "\"k7m2-QX4P\""})
        CHECK(p(t).code == "K7M2QX4P" && p(t).internet && p(t).addresses.empty() && p(t).error.empty());
    CHECK(p("Movie Night").code == "Movie Night" && !p("Movie Night").internet); // a password: this network only
    CHECK(p("abc").code == "abc" && !p("abc").internet);
    auto t = p("Join me: syncplay://join?code=ABC234&url=ws%3A%2F%2F192.168.1.5%3A49152 ok?");
    CHECK(t.code == "ABC234" && t.addresses == std::vector<std::string>{"ws://192.168.1.5:49152"} && !t.requireV2 && !t.internet);
    t = p("syncplay://join/?code=K7M2QX4P&v=2&url=ws%3A%2F%2F10.0.0.2%3A1&alt=ws%3A%2F%2F8.8.4.4%3A2&net=1");
    CHECK(t.addresses.size() == 2 && t.requireV2 && t.internet);
    t = p("https://example.com/j?code=K7M2-QX4P");
    CHECK(t.code == "K7M2QX4P" && t.internet && t.error.empty());
    t = p("192.168.1.5:49152 abc234");
    CHECK(t.code == "ABC234" && t.addresses == std::vector<std::string>{"ws://192.168.1.5:49152"});
    t = p("ws://192.168.1.5:49152 my room");
    CHECK(t.code == "my room" && t.addresses.size() == 1);
    CHECK(p("192.168.1.5 K7M2QX4P").addresses == std::vector<std::string>{"ws://192.168.1.5:49152"});
    for (const char* bad : {"", "  ", "192.168.1.5:49152", "syncplay://join?url=ws%3A%2F%2Fx", "syncplay://join",
                            "syncplay://join?code=ABC234&url=file%3A%2F%2Fc", "syncplay://join?code=A&url=ws%3A%2F%2Fa%0Ab",
                            "ftp://x ABC234"})
        CHECK(!p(bad).error.empty() && p(bad).code.empty());
    CHECK(!p(std::string(9000, 'a')).error.empty());
    CHECK(p("\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85 \xD8\xAF\xD9\x86\xDB\x8C\xD8\xA7").error.empty()); // Persian password
    Person h("H");
    openRoom(h.s, port(1));
    t = p(h.s.inviteLink());
    CHECK(t.code == h.s.sessionCode() && t.requireV2 && t.internet && t.addresses.size() == 1);
    CHECK(p(h.s.inviteLink1x(false)).addresses == t.addresses && h.s.inviteLink1x(true).empty());
}

// How far apart two computers are, over a network like the given one.
static void steady(double delay, double jitter, double limit) {
    Person<LivePlayer> h("H"), g("G");
    const Sessions all{&h.s, &g.s};
    openRoom(h.s, port(1));
    NoisyRoad road(port(1), delay, jitter);
    enter(all, g.s, road.here, h.s.sessionCode());
    CHECK(g.s.hostOnline());
    h.p.base = 600;
    h.p.play();
    h.s.notifyLocalAction();
    CHECK(pump(all, 5s, [&] { return g.p.on && std::abs(g.p.exact() - h.p.exact()) < 1; }));
    const auto measure = [&](const char* what, std::chrono::milliseconds settle) {
        pump(all, settle);
        const int speeds = g.p.speeds, seeks = g.p.seeks;
        std::vector<double> errors;
        const auto end = std::chrono::steady_clock::now() + 6s;
        while (std::chrono::steady_clock::now() < end) {
            pump(all, 15ms);
            errors.push_back(std::abs(g.p.exact() - h.p.exact()) * 1000);
        }
        std::sort(errors.begin(), errors.end());
        const double p95 = errors[errors.size() * 95 / 100];
        std::printf("      %-12s half %.0f ms, 95%% %.0f ms, worst %.0f ms; %d speed changes, %d seeks\n", what,
                    errors[errors.size() / 2], p95, errors.back(), g.p.speeds - speeds, g.p.seeks - seeks);
        CHECK(p95 < limit);
        CHECK(g.p.seeks == seeks && g.p.speeds - speeds < 20);
    };
    measure("steady", 5s);
    h.p.seek(3000);
    pump(all, 120ms);
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return g.p.exact() > 2990; }));
    measure("after a seek", 4s);
    h.p.setSpeed(1.5);
    h.s.notifyLocalAction();
    measure("at 1.5x", 5s);
}
static void steady_lan() { steady(1, 2, 40); }
static void steady_net() { steady(40, 40, 80); }
static void steady_bad() { steady(90, 160, 150); } // a poor mobile connection; no promise, but usable

static void countdown() {
    Person<LivePlayer> h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    openRoom(h.s, port(1));
    NoisyRoad road(port(1), 30, 20);
    enter(all, a.s, road.here, h.s.sessionCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    h.p.base = 10;
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return a.p.exact() == 10 && b.p.exact() == 10; }));
    pump(all, 1500ms); // the clocks are compared
    h.s.startCountdown(2);
    CHECK(h.saw("count"));
    CHECK(pump(all, 1s, [&] { return a.saw("count") && b.saw("count"); }));
    CHECK(!h.p.on && !a.p.on);
    double startH = 0, startA = 0, startB = 0;
    CHECK(pump(all, 4s, [&] {
        if (h.p.on && !startH) startH = ms();
        if (a.p.on && !startA) startA = ms();
        if (b.p.on && !startB) startB = ms();
        return startH && startA && startB;
    }));
    std::printf("      started %.0f and %.0f ms from the host\n", startA - startH, startB - startH);
    CHECK(std::abs(startA - startH) < 40 && std::abs(startB - startH) < 40);
    CHECK(a.p.seeks <= 2);
    h.p.pause();
    h.s.notifyLocalAction();
    pump(all, 300ms);
    h.s.startCountdown(3);
    CHECK(pump(all, 1s, [&] { return a.count("count") == 2; }));
    a.s.requestPause(); // anybody can call it off
    CHECK(pump(all, 2s, [&] { return a.saw("count off") && h.saw("count off") && b.saw("count off"); }));
    pump(all, 3s);
    CHECK(!h.p.on && !a.p.on && !b.p.on);
}

static void wait_for_all() {
    Person<LivePlayer> h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    SyncSession::SessionOptions o;
    o.waitForEveryone = true;
    h.s.setOptions(o);
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    h.p.play();
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return a.p.on && b.p.on; }));
    a.s.setLocalBuffering(true); // a hiccup: nobody stops
    pump(all, 600ms);
    a.s.setLocalBuffering(false);
    pump(all, 800ms);
    CHECK(h.p.on && h.count("wait") == 0);
    a.s.setLocalBuffering(true);
    CHECK(pump(all, 3s, [&] { return !h.p.on && !b.p.on && b.saw("wait A") && h.saw("wait A"); }));
    h.s.notifyLocalAction(); // the app notices that the player has stopped
    pump(all, 500ms);
    CHECK(!h.p.on && b.count("action H") <= 1 && b.count("action H pause") == 0);
    a.s.setLocalBuffering(false);
    CHECK(pump(all, 3s, [&] { return h.p.on && a.p.on && b.p.on && b.saw("wait over") && h.saw("wait over"); }));
    // The host decides to go on, and is not stopped again for the same person.
    a.s.setLocalBuffering(true);
    CHECK(pump(all, 3s, [&] { return !h.p.on; }));
    pump(all, 500ms);
    h.p.play();
    h.s.notifyLocalAction();
    pump(all, 2s);
    CHECK(h.p.on && b.p.on);
    a.s.setLocalBuffering(false);
    pump(all, 300ms);
    // Our own film is loading: the guests do not run ahead.
    h.s.setLocalBuffering(true);
    CHECK(pump(all, 3s, [&] { return !b.p.on && b.count("wait H") > 0; }));
    h.s.setLocalBuffering(false);
    CHECK(pump(all, 3s, [&] { return b.p.on; }));
}

// Another film while we wait: guests are never told to wait while the host's film runs.
static void wait_other_film() {
    Person<LivePlayer> h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    SyncSession::SessionOptions o;
    o.waitForEveryone = true;
    h.s.setOptions(o);
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    h.p.play();
    h.s.notifyLocalAction();
    a.s.setLocalBuffering(true);
    CHECK(pump(all, 4s, [&] { return !h.p.on && !b.p.on; }));
    h.s.setLocalMedia("C:/other.mkv", "Other", 200, 7200, "other");
    h.p.play();
    h.s.notifyLocalAction();
    double apart = 0, since = 0;
    pump(all, 5s, [&] {
        since = h.p.on == b.p.on ? 0 : since ? since : ms();
        apart = std::max(apart, since ? ms() - since : 0);
        return false;
    });
    std::printf("      host and guest apart for %.0f ms at most\n", apart);
    CHECK(apart < 1200);
    a.s.setLocalBuffering(false);
    CHECK(pump(all, 4s, [&] { return h.p.on && b.p.on; }));
}

// The guest's copy is shorter. Its end is no reason to begin again.
static void shorter_copy() {
    Person<LivePlayer> h("H"), a("A");
    const Sessions all{&h.s, &a.s};
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    h.p.base = 95;
    h.p.play();
    h.s.notifyLocalAction();
    a.p.dur = 98;
    CHECK(pump(all, 3s, [&] { return a.p.on; }));
    CHECK(pump(all, 5s, [&] { return a.p.exact() >= 98; }));
    a.p.on = false; // what the player does at the end
    a.p.base = 98;
    const int seeks = a.p.seeks;
    pump(all, 4s);
    CHECK(!a.p.on && a.p.seeks == seeks);
    h.p.seek(50); // back to a part that is there
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return a.p.on && a.p.exact() > 49 && a.p.exact() < 56; }));
}

// Nobody is waited for longer than 30 seconds.
static void wait_limit() {
    Person<LivePlayer> h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    SyncSession::SessionOptions o;
    o.waitForEveryone = true;
    h.s.setOptions(o);
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    h.p.play();
    h.s.notifyLocalAction();
    a.s.setLocalBuffering(true);
    CHECK(pump(all, 4s, [&] { return !h.p.on; }));
    const double start = ms();
    CHECK(pump(all, 40s, [&] { return h.p.on; }));
    CHECK(ms() - start > 28000 && ms() - start < 32000);
    CHECK(h.saw("gave up A") && pump(all, 2s, [&] { return b.saw("gave up A") && b.p.on; }));
    pump(all, 2s);
    CHECK(h.p.on);
}

// A file of 1 GB that takes no space, with something to compare in some places.
struct BigFilm {
    static constexpr int64_t kSize = 1LL << 30;
    std::string path = Utf8FromPath(fs::absolute("film.mkv"));
    std::vector<int64_t> places;
    BigFilm() {
        const HANDLE f = CreateFileW(WideFromUtf8(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD n = 0;
        DeviceIoControl(f, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &n, nullptr);
        std::mt19937_64 rng{7};
        for (int i = 0; i < 12; ++i) {
            const int64_t at = i == 0 ? 0 : i == 1 ? kSize - (1 << 20) : static_cast<int64_t>(rng() % (kSize - (2 << 20)));
            std::vector<uint64_t> block((1 << 20) / 8);
            for (auto& v : block) v = rng();
            LARGE_INTEGER to;
            to.QuadPart = at;
            SetFilePointerEx(f, to, nullptr, FILE_BEGIN);
            WriteFile(f, block.data(), 1 << 20, &n, nullptr);
            places.push_back(at);
        }
        CloseHandle(f);
    }
    ~BigFilm() { std::error_code ec; fs::remove(PathFromUtf8(path), ec); }
    std::string hashAt(int64_t at, size_t bytes) const {
        std::ifstream in(PathFromUtf8(path), std::ios::binary);
        in.seekg(at);
        std::vector<uint8_t> data(bytes);
        in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(bytes));
        return Sha1Hex(data);
    }
};
static std::string readAll(RemoteFile& file, int64_t at, size_t bytes) {
    std::vector<uint8_t> data(bytes);
    size_t done = 0;
    while (done < bytes) {
        const int64_t n = file.read(at + static_cast<int64_t>(done), reinterpret_cast<char*>(data.data()) + done, bytes - done);
        if (n <= 0) return "ended " + std::to_string(n);
        done += static_cast<size_t>(n);
    }
    return Sha1Hex(data);
}

static void host_film() {
    BigFilm film;
    Person<LivePlayer> h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    h.s.setLocalMedia(film.path, "Big film", BigFilm::kSize, 7200, "hash1");
    openRoom(h.s, port(1));
    NoisyRoad road(port(1), 2, 2);
    enter(all, a.s, road.here, h.s.sessionCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    CHECK(pump(all, 3s, [&] { return !a.s.hostMedia().streamId.empty() && !b.s.hostMedia().streamId.empty(); }));
    CHECK(a.s.hostMedia().title == "Big film" && a.s.hostMedia().size == BigFilm::kSize);
    CHECK(!openRemoteFile("0123456789abcdef") && !openRemoteFile(""));
    h.p.play();
    h.s.notifyLocalAction();

    std::atomic<bool> done{false}, cutNow{false}, straightDone{false};
    std::atomic<int> wrong{0}, reads{0};
    std::atomic<int64_t> bytes{0};
    const auto file = a.s.openHostFile();
    const auto other = b.s.openHostFile();
    CHECK(file && other && file->size() == BigFilm::kSize);
    if (!file || !other) return;
    std::thread reader([&] {
        std::mt19937_64 rng{11};
        for (int i = 0; i < 40; ++i) {
            const int64_t at = film.places[rng() % film.places.size()] + static_cast<int64_t>(rng() % 700000);
            const size_t n = 1 + rng() % 300000;
            const std::string got = readAll(*file, at, n);
            if (at + static_cast<int64_t>(n) <= BigFilm::kSize && got != film.hashAt(at, n)) ++wrong;
            ++reads;
            if (i == 20) cutNow = true;
        }
        done = true;
    });
    std::thread straight([&] { // as a player reads: one long run
        std::vector<char> buf(128 * 1024);
        const double end = ms() + 3000;
        for (int64_t at = 0; ms() < end;) {
            const int64_t n = other->read(at, buf.data(), buf.size());
            if (n == 0 && at == BigFilm::kSize) { at = 0; continue; } // fast enough to see the end
            if (n <= 0) { ++wrong; break; }
            at += n;
            bytes += n;
        }
        straightDone = true;
    });
    // Meanwhile playback stays together.
    double worst = 0;
    bool cut = false;
    CHECK(pump(all, 40s, [&] {
        if (cutNow && !cut) { cut = true; road.cut(); }
        if (b.p.on && b.s.hostOnline()) worst = std::max(worst, std::abs(b.p.exact() - h.p.exact()));
        return done && straightDone;
    }));
    if (!done) file->cancel();
    if (!straightDone) other->cancel();
    reader.join();
    straight.join();
    std::printf("      %d reads, %d wrong; %.0f MB/s to the other guest; at most %.0f ms apart meanwhile\n",
                reads.load(), wrong.load(), bytes / 3e6, worst * 1000);
    CHECK(wrong == 0 && cut && bytes > 30'000'000);
    CHECK(readAll(*file, BigFilm::kSize, 10) == "ended 0");

    // Cancelled while it waits for a dead connection: wakes at once.
    road.refuse = true;
    road.cut();
    pump(all, 200ms);
    double woke = 0;
    std::thread stuck([&] { readAll(*file, film.places[5] + 40'000'000, 1000); woke = ms(); });
    pump(all, 500ms);
    CHECK(woke == 0);
    const double at = ms();
    file->cancel();
    stuck.join();
    CHECK(woke - at < 100);
    road.refuse = false;
    CHECK(pump(all, 15s, [&] { return a.s.hostOnline(); }));

    // Another film: the old one ends, and its id opens nothing.
    const std::string old = b.s.hostMedia().streamId;
    h.s.setLocalMedia(film.path, "Other", BigFilm::kSize, 7200, "hash2");
    CHECK(pump(all, 3s, [&] { return b.s.hostMedia().streamId != old && a.s.hostMedia().streamId != old; }));
    CHECK(readAll(*other, 5'000'000, 10) == "ended -1" && !openRemoteFile(old));
    CHECK(openRemoteFile(b.s.hostMedia().streamId) != nullptr);
    SyncSession::SessionOptions o;
    o.letGuestsStreamFile = false;
    h.s.setOptions(o);
    CHECK(pump(all, 3s, [&] { return b.s.hostMedia().streamId.empty() && b.s.hostMedia().size > 0; }));

    // A 1.x peer cannot read it, whatever it sends.
    OldGuest x(all, port(1), h.s.sessionCode(), "X");
    std::vector<std::byte> request(33, std::byte{'0'});
    request[0] = std::byte{'R'};
    x.ws->send(request.data(), request.size());
    pump(all, 300ms);
    CHECK(x.binaries == 0 && h.s.guestCount() == 3);
}

// A large file and a film through encrypted links, with small messages in between: nothing is
// lost, nothing waits long, nobody drops out. (Sending from the library's "room again" callback
// once lost a message now and then, which also broke the encryption of that link.)
static void big_share() {
    std::string body(40 << 20, 0);
    std::mt19937 rng{5};
    for (size_t i = 0; i + 4 <= body.size(); i += 4) {
        const uint32_t v = rng();
        std::memcpy(&body[i], &v, 4);
    }
    std::ofstream("big.bin", std::ios::binary) << body;
    BigFilm film;
    Person h("H"), a("A"), b("B");
    const Sessions all{&h.s, &a.s, &b.s};
    h.s.setLocalMedia(film.path, "Film", BigFilm::kSize, 7200, "hash1");
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    enter(all, b.s, port(1), h.s.sessionCode());
    CHECK(pump(all, 3s, [&] { return b.s.encrypted() && !b.s.hostMedia().streamId.empty(); }));
    std::string saved[2];
    int dropped = 0;
    SyncSession* const takers[2]{&h.s, &b.s};
    for (int i = 0; i < 2; ++i)
        takers[i]->setShareProgressCallback([&, i](const std::string&, const std::string&, const std::string&, const std::string& path,
                                                   int64_t, int64_t, bool, bool done, bool) { if (done) saved[i] = path; });
    CHECK(a.s.sendSharedFile("big.bin"));
    CHECK(pump(all, 5s, [&] { return !h.s.pendingShareOffers().empty() && !b.s.pendingShareOffers().empty(); }));
    for (auto* s : takers)
        s->acceptShare(s->pendingShareOffers()[0].id, Utf8FromPath(fs::absolute(s == &h.s ? "h" : "b")));
    const auto file = b.s.openHostFile();
    std::atomic<bool> stop{false};
    std::atomic<int64_t> bytes{0};
    std::thread reader([&] {
        std::vector<char> buf(128 * 1024);
        for (int64_t at = 0; !stop;) {
            const int64_t n = file->read(at, buf.data(), buf.size());
            if (n <= 0) break;
            at += n;
            bytes += n;
        }
    });
    double lastChat = 0, worst = 0, sentAt = 0;
    size_t sent = 0;
    const double start = ms();
    CHECK(pump(all, 40s, [&] {
        if (b.chats.size() == sent && ms() - lastChat > 30) {
            if (sent) worst = std::max(worst, lastChat - sentAt);
            SyncSession::ChatMessage m;
            m.text = std::to_string(sent++);
            sentAt = lastChat = ms();
            h.s.sendChat(m);
        } else if (b.chats.size() != sent) {
            lastChat = ms();
        }
        dropped += a.s.signalingState() != "Connected" || b.s.signalingState() != "Connected" ||
                   h.s.signalingState() != "Connected";
        return !saved[0].empty() && !saved[1].empty();
    }));
    std::printf("      %.1f s, %zu messages, slowest %.0f ms; %.0f MB of the film meanwhile\n", (ms() - start) / 1000, sent, worst, bytes / 1e6);
    stop = true;
    file->cancel();
    reader.join();
    CHECK(dropped == 0 && worst < 500 && sent > 5);
    for (size_t i = 0; i < b.chats.size(); ++i)
        if (b.chats[i].text != std::to_string(i)) { CHECK(!"a message is missing"); break; }
    CHECK(slurp(PathFromUtf8(saved[0])) == body && slurp(PathFromUtf8(saved[1])) == body);
}

// Eight guests, one of them stuck: the other seven do not notice.
static void eight_guests() {
    Person<LivePlayer> h("H");
    std::vector<std::unique_ptr<Person<LivePlayer>>> guests;
    Sessions all{&h.s};
    openRoom(h.s, port(1));
    for (int i = 0; i < 7; ++i) {
        guests.push_back(std::make_unique<Person<LivePlayer>>("G" + std::to_string(i)));
        all.push_back(&guests.back()->s);
        guests.back()->s.joinSession(url(port(1)), h.s.sessionCode());
    }
    const SOCKET slow = stalledGuest(port(1), h.s.sessionCode(), [&] { pump(all, 500ms); });
    CHECK(pump(all, 10s, [&] { return h.s.guestCount() == 8 && h.s.roster().size() == 9; }));
    h.p.play();
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return std::all_of(guests.begin(), guests.end(), [](auto& g) { return g->p.on; }); }));
    { std::ofstream f("big.bin", std::ios::binary); f << std::string(40 << 20, 'x'); }
    CHECK(guests[0]->s.sendSharedFile("big.bin")); // fills the stuck one's queue
    double worst = 0, tick = 0;
    for (int i = 0; i < 12; ++i) {
        g_longestTick = 0;
        const double before = ms();
        const int seconds = 1000 + 100 * i;
        h.p.seek(seconds);
        h.p.busyUntil = 0;
        h.s.notifyLocalAction();
        CHECK(pump(all, 3s, [&] {
            return std::all_of(guests.begin(), guests.end(), [&](auto& g) { return std::abs(g->p.exact() - h.p.exact()) < 1; });
        }));
        tick = std::max(tick, g_longestTick);
        CHECK(std::all_of(guests.begin(), guests.end(), [](auto& g) { return g->s.signalingState() == "Connected"; }));
        worst = std::max(worst, ms() - before);
        pump(all, 150ms);
    }
    std::printf("      slowest seek reached seven guests after %.0f ms; longest tick %.0f ms\n", worst, tick);
    CHECK(worst < 400 && tick < 100);
    closesocket(slow);
}

// The connection dies without a word: noticed by silence, and everything goes on afterwards.
static void half_open() {
    Person<LivePlayer> h("H"), g("G");
    const Sessions all{&h.s, &g.s};
    openRoom(h.s, port(1));
    NoisyRoad road(port(1), 1, 1);
    enter(all, g.s, road.here, h.s.sessionCode());
    const std::string pid = g.s.selfPid();
    h.p.play();
    h.s.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return g.p.on; }));
    road.frozen = true;
    const double start = ms();
    CHECK(pump(all, 15s, [&] { return g.s.signalingState() == "Reconnecting" && h.sees("G") && h.sees("G")->away; }));
    std::printf("      noticed after %.1f s\n", (ms() - start) / 1000);
    CHECK(ms() - start < 11000);
    SyncSession::ChatMessage m;
    m.text = "still here?";
    CHECK(g.s.sendChat(m)); // kept until we are back
    CHECK(h.sees("G")->pid == pid);
    h.p.seek(4000);
    road.cut();
    road.frozen = false;
    CHECK(pump(all, 15s, [&] { return g.s.hostOnline() && !h.chats.empty() && std::abs(g.p.exact() - h.p.exact()) < 0.3; }));
    CHECK(h.chats.size() == 1 && h.sees("G")->pid == pid && !h.sees("G")->away && h.s.roster().size() == 2);
    // A changed network is checked at once instead of after the silence.
    road.frozen = true;
    pump(all, 100ms);
    const double again = ms();
    g.s.networkChanged();
    CHECK(pump(all, 6s, [&] { return g.s.signalingState() == "Reconnecting"; }));
    CHECK(ms() - again < 4000);
    road.cut();
    road.frozen = false;
    CHECK(pump(all, 10s, [&] { return g.s.hostOnline(); }));
}

// The host's app starts again: same code, same port, and the guest is back by itself.
static void comes_back() {
    BigFilm film;
    Person g("G");
    std::string code, stream;
    std::shared_ptr<RemoteFile> file;
    {
        Person h("H");
        h.s.setLocalMedia(film.path, "Film", BigFilm::kSize, 7200, "hash1");
        openRoom(h.s, port(1));
        code = h.s.sessionCode();
        enter({&h.s, &g.s}, g.s, port(1), code);
        CHECK(pump({&h.s, &g.s}, 3s, [&] { return !g.s.hostMedia().streamId.empty(); }));
        file = g.s.openHostFile();
        CHECK(file && file->size() == BigFilm::kSize);
    }
    std::atomic<bool> read{false};
    std::string got;
    std::thread reader([&] { got = readAll(*file, film.places[4], 200000); read = true; });
    pump({&g.s}, 500ms);
    CHECK(!read && g.s.sessionActive());
    Person h("H");
    h.s.setLocalMedia(film.path, "Film", BigFilm::kSize, 7200, "hash1");
    h.s.setResumeCode(code);
    openRoom(h.s, port(1));
    CHECK(h.s.sessionCode() == code);
    const Sessions all{&h.s, &g.s};
    CHECK(pump(all, 15s, [&] { return g.s.hostOnline() && read; })); // the film too, from the same file
    if (!read) file->cancel();
    reader.join();
    CHECK(got == film.hashAt(film.places[4], 200000));

    // A new code: those inside stay, and can still come back; the old code is dead.
    h.s.newCode();
    CHECK(h.s.sessionCode() != code && h.s.sessionCode().size() == 8);
    CHECK(pump(all, 3s, [&] { return g.s.sessionCode() == h.s.sessionCode(); }));
    CHECK(g.s.hostOnline());
    Person late("L");
    late.s.joinSession(url(port(1)), code);
    const Sessions three{&h.s, &g.s, &late.s};
    CHECK(pump(three, 5s, [&] { return !late.s.sessionActive(); }));
    CHECK(late.s.lastErrorReason() == "unknown_code");
    h.s.disconnectSession();
    pump(three, 200ms);
    h.s.startHostSession(); // another room
    CHECK(h.s.sessionCode() != g.s.sessionCode());
    CHECK(pump(three, 15s, [&] { return !g.s.sessionActive(); }));
    CHECK(g.s.lastErrorReason() == "new_room");
    late.s.joinSession("ws://127.0.0.1:1", "ABCDEFGH");
    CHECK(pump(three, 15s, [&] { return !late.s.sessionActive(); }));
    CHECK(late.s.lastErrorReason() == "unreachable");
    late.s.joinSession("ws://:1", "ABCDEFGH");
    CHECK(late.s.lastErrorReason() == "bad_url");
}

// Whatever a peer sends, nobody falls over.
static void fuzz() {
    std::mt19937 rng{std::random_device{}()};
    const unsigned seed = rng();
    std::printf("      seed %u\n", seed);
    rng.seed(seed);
    const std::vector<std::string> types{"join", "state", "file", "open_url", "chat", "reaction", "buffering", "intent", "ping",
                                         "pong", "share_meta", "share_chunk", "share_done", "share_flow", "relay_voice_start",
                                         "relay_voice_frame", "peer_update", "join_error", "chat_react", "typing", "seen",
                                         "presence", "call", "countdown", "leave", "let_in", "hello", "confirm", "nonsense"};
    const std::vector<std::string> keys{"id", "text", "sender", "size", "duration", "hash", "timestamp", "playing", "speed", "seq",
                                        "at", "act", "by", "byPid", "val", "roster", "you", "hostPid", "guestControl", "names",
                                        "guests", "host", "emoji", "on", "ready", "file", "time", "call", "muted", "ping", "film",
                                        "replyTo", "image", "name", "stream", "url", "action", "value", "totalChunks", "index",
                                        "data", "from", "t", "st", "code", "pid", "pidKey", "caps", "knock", "role", "paused"};
    const auto value = [&](auto&& self, int depth) -> json {
        switch (rng() % (depth > 2 ? 9 : 11)) {
        case 0: return nullptr;
        case 1: return rng() % 2 == 0;
        case 2: return static_cast<int64_t>(rng()) * (rng() % 2 ? 1 : -1);
        case 3: return 1e308 * (rng() % 2 ? 1 : -1);
        case 4: return -1;
        case 5: return std::string(rng() % 300, static_cast<char>('a' + rng() % 26));
        case 6: return "0123456789abcdef";
        case 7: return static_cast<double>(rng() % 100000) / 7;
        case 8: return "\xF0\x9F\x91\x8D";
        case 9: { json a = json::array(); for (unsigned i = rng() % 5; i; --i) a.push_back(self(self, depth + 1)); return a; }
        default: { json o = json::object(); for (unsigned i = rng() % 5; i; --i) o[keys[rng() % keys.size()]] = self(self, depth + 1); return o; }
        }
    };
    const auto message = [&](const std::string& code) {
        json j{{"type", types[rng() % types.size()]}};
        for (unsigned i = rng() % 9; i; --i) j[keys[rng() % keys.size()]] = value(value, 0);
        if (rng() % 2) j["code"] = code;
        std::string text = j.dump(-1, ' ', false, json::error_handler_t::replace);
        if (rng() % 12 == 0) text.resize(rng() % (text.size() + 1));
        if (rng() % 12 == 0 && !text.empty()) text[rng() % text.size()] = static_cast<char>(rng() % 128);
        return text;
    };
    const auto blob = [&] {
        std::vector<std::byte> data(1 + rng() % (rng() % 10 ? 60 : 5000));
        for (auto& b : data) b = static_cast<std::byte>(rng());
        data[0] = std::byte("VRDF\0h"[rng() % 6]);
        return data;
    };

    // At a host, from outside and from inside the room.
    Person h("H"), g("G");
    const Sessions all{&h.s, &g.s};
    openRoom(h.s, port(1));
    enter(all, g.s, port(1), h.s.sessionCode());
    CHECK(g.s.hostOnline());
    for (int round = 0; round < 25; ++round) {
        auto ws = rawPeer(all, port(1));
        if (!ws->isOpen()) continue;
        try {
            if (round % 2)
                ws->send(json{{"type", "join"}, {"role", "guest"}, {"code", h.s.sessionCode()}, {"name", "Z"},
                              {"caps", {"v2"}}, {"pid", "00000000000000aa"}}.dump());
            for (int i = 0; i < 60; ++i) {
                if (rng() % 4) ws->send(message(h.s.sessionCode()));
                else { const auto b = blob(); ws->send(b.data(), b.size()); }
            }
        } catch (const std::exception&) {} // it may well throw us out
        pump(all, 20ms);
        if (round % 3 == 0) ws->forceClose(); else ws->close();
    }
    pump(all, 500ms);
    CHECK(h.s.signalingState() == "Connected" && h.s.sessionActive());
    CHECK(g.s.sessionActive() && g.s.hostOnline());
    CHECK(std::isfinite(h.p.t) && std::isfinite(g.p.t) && h.s.roster().size() < 70);

    // At a guest, from a host that has gone mad. The sentences it sends are whole ones here:
    // what is tested is the meaning.
    OldHost mad(port(2));
    Person v("V");
    for (int round = 0; round < 12; ++round) {
        v.s.joinSession(url(port(2)), "ABC234");
        pump({&v.s}, 2s, [&] { return v.s.hostOnline(); });
        try {
            mad.send({{"type", "peer_update"}, {"host", true}, {"guests", 1}, {"names", {"V"}}, {"hostName", "Mad"},
                      {"roster", {{{"pid", "00000000000000aa"}, {"name", "Mad"}, {"host", true}, {"v2", true}}}},
                      {"hostPid", "00000000000000aa"}, {"you", v.s.selfPid()}});
            for (int i = 0; i < 80; ++i) {
                const std::string text = message("abc234");
                std::lock_guard lock(mad.mutex);
                if (rng() % 5) mad.guest->send(text);
                else { const auto b = blob(); mad.guest->send(b.data(), b.size()); }
            }
        } catch (const std::exception&) {}
        pump({&v.s}, 60ms);
    }
    CHECK(std::isfinite(v.p.t) && v.p.t >= 0 && std::isfinite(v.p.sp) && v.p.sp > 0 && v.p.sp <= 100);
}

// Impatient people: hosting, joining and leaving as fast as they can click.
static void storm() {
    const double start = ms();
    Person h("H");
    Person a("A");
    const Sessions all{&h.s, &a.s};
    double longest = 0;
    const auto timed = [&](const std::function<void()>& f) { const double t = ms(); f(); longest = std::max(longest, ms() - t); };
    for (int i = 0; i < 25; ++i) {
        h.s.setSignalingPort(port(1));
        timed([&] { h.s.startHostSession(); });
        if (i % 3 == 0) pump(all, 20ms);
        timed([&] { a.s.joinSession(url(port(1)), h.s.sessionCode()); });
        if (i % 2) pump(all, 15ms);
        if (i % 4 == 1) timed([&] { a.s.joinTarget(SyncSession::parseJoinText(h.s.displayCode())); });
        pump(all, 5ms);
        if (i % 5 == 0) timed([&] { a.s.disconnectSession(); });
        if (i % 4 == 0) timed([&] { h.s.disconnectSession(); });
    }
    for (int i = 0; i < 10; ++i) { // gone while still connecting
        auto brief = std::make_unique<Person<>>("Brief");
        brief->s.joinSession(url(port(1)), h.s.sessionCode());
        if (i % 2) pump({&brief->s, &h.s}, 10ms);
        timed([&] { brief.reset(); });
    }
    a.s.disconnectSession();
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    CHECK(a.s.hostOnline() && h.s.guestCount() >= 1);
    std::printf("      %.1f s; one click took at most %.0f ms\n", (ms() - start) / 1000, longest);
    CHECK(longest < 1500);
}
