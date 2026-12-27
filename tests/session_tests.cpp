// End-to-end checks for the relay and session layer, over loopback only.
// Usage: session_tests            every case, each in its own process, several at a time
//        session_tests <case>...  those cases here, with all their output
// Exit code 0 = pass. Ports are random free ones below 49152 on purpose: Windows
// reserves random blocks of the dynamic range above it.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <rtc/rtc.hpp>

#include "core/logging.h"
#include "core/port_mapping.h"
#include "core/string_utils.h"
#include "core/utf.h"
#include "sync/sync_session.h"


using namespace std::chrono_literals;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(cond) \
    do { const bool ok = (cond); std::printf("%s  %s\n", ok ? "ok  " : "FAIL", #cond); \
         if (!ok) ++g_failed; } while (0)

struct FakePlayer : PlaybackController {
    double t = 0, sp = 1, dur = 7200;
    int seeks = 0;
    bool playing = false;
    bool loadFile(const std::string&) override { return true; }
    void play() override { playing = true; }
    void pause() override { playing = false; }
    void seek(double x) override { t = x; ++seeks; }
    void setSpeed(double s) override { sp = s; }
    bool isPlaying() const override { return playing; }
    double currentTime() const override { return t; }
    double duration() const override { return dur; }
    double speed() const override { return sp; }
};

// A random free port for each number used below, the same one for the whole process.
static int port(int key) {
    static std::map<int, int> ports;
    int& found = ports[key];
    static std::mt19937 rng{std::random_device{}()};
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    while (!found) {
        const int candidate = std::uniform_int_distribution<int>(20000, 48000)(rng);
        const SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<u_short>(candidate));
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0)
            found = candidate;
        closesocket(s);
    }
    return found;
}

using Sessions = std::vector<SyncSession*>;
static double g_longestTick = 0; // ms; tick() runs on the GUI thread

static bool pump(const Sessions& all, std::chrono::milliseconds max,
                 const std::function<bool()>& until = {}) {
    const auto end = std::chrono::steady_clock::now() + max;
    while (std::chrono::steady_clock::now() < end) {
        for (auto* s : all) {
            const auto before = std::chrono::steady_clock::now();
            s->tick();
            g_longestTick = std::max(g_longestTick, std::chrono::duration<double, std::milli>(
                                                        std::chrono::steady_clock::now() - before).count());
        }
        if (until && until())
            return true;
        std::this_thread::sleep_for(3ms);
    }
    return !until;
}

static std::string url(int port) { return "ws://127.0.0.1:" + std::to_string(port); }

static void host(SyncSession& h, int port, const char* password = "") {
    h.setNickname("Host");
    h.setSignalingPort(port);
    h.setSessionPassword(password);
    h.setLocalFileInfo(100, 7200, "abc");
    h.startHostSession();
    pump({&h}, 3s, [&] { return h.signalingState() == "Connected"; });
}

static void join(SyncSession& h, SyncSession& g, int port, const std::string& code) {
    g.setNickname("G");
    g.setLocalFileInfo(100, 7200, "abc");
    g.joinSession(url(port), code);
    pump({&h, &g}, 3s, [&] { return g.hostOnline() && h.guestCount() > 0; });
}

static std::shared_ptr<rtc::WebSocket> rawPeer(const Sessions& all, int port) {
    auto ws = std::make_shared<rtc::WebSocket>();
    ws->open(url(port));
    pump(all, 3s, [&] { return ws->isOpen(); });
    return ws;
}

static std::string joinMsg(const std::string& role, const std::string& code, const std::string& name) {
    return "{\"type\":\"join\",\"role\":\"" + role + "\",\"code\":\"" + code + "\",\"name\":\"" + name + "\"}";
}

static void malformed() {
    FakePlayer p;
    SyncSession h(&p);
    host(h, port(28211));
    auto ws = rawPeer({&h}, port(28211));
    for (const char* m : {"{\"type\":1}", "[]", "nope", "{\"type\":\"join\",\"code\":5}", "{\"type\":\"chat\"}"})
        ws->send(std::string(m));
    ws->send(joinMsg("guest", h.sessionCode(), std::string(63, 'a') + "\xD8\xB9"));
    CHECK(pump({&h}, 3s, [&] { return h.guestCount() == 1; }));
    CHECK(h.signalingState() == "Connected");
}

static void spoof() {
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, port(28212));
    a.playing = true;
    a.t = b.t = 1000;
    join(h, g, port(28212), h.sessionCode());
    auto ws = rawPeer({&h, &g}, port(28212));
    ws->send(joinMsg("guest", h.sessionCode(), "X"));
    ws->send(std::string("{\"type\":\"state\",\"timestamp\":5,\"playing\":false,\"speed\":1,\"seq\":9000000000000}"));
    pump({&h, &g}, 700ms);
    CHECK(b.t > 900);
    a.t = 2000;
    h.notifyLocalAction();
    CHECK(pump({&h, &g}, 3s, [&] { return b.t > 1990 && b.playing; }));
}

static void takeover() {
    FakePlayer a;
    SyncSession h(&a);
    host(h, port(28213));
    auto ws = rawPeer({&h}, port(28213));
    bool refused = false;
    ws->onMessage({}, [&](rtc::string s) { if (s.find("not_host") != std::string::npos) refused = true; });
    ws->send(joinMsg("host", h.sessionCode(), "Evil"));
    CHECK(pump({&h}, 3s, [&] { return refused; }));
    pump({&h}, 300ms);
    CHECK(h.signalingState() == "Connected");
}

// The host's own link drops with nobody else connected, then reconnects.
static void host_blip() {
    SignalingServer server;
    CHECK(server.start(port(28214)));
    const std::string code = server.createSession();
    for (int i = 0; i < 2; ++i) {
        SignalingClient c;
        bool online = false, refused = false;
        c.setPeerUpdateCallback([&](bool hostOn, int, const std::vector<std::string>&, const std::string&) { online = hostOn; });
        c.setJoinErrorCallback([&](const std::string&) { refused = true; });
        c.setHostKey(server.hostKey(code));
        c.connectToServer(url(port(28214)));
        c.joinSession(code, "host", "relay");
        for (int n = 0; n < 600 && !online && !refused; ++n) {
            server.pumpEvents();
            c.pumpEvents();
            std::this_thread::sleep_for(5ms);
        }
        CHECK(online && !refused);
        c.disconnect();
        for (int n = 0; n < 60; ++n) {
            server.pumpEvents();
            std::this_thread::sleep_for(5ms);
        }
    }
}

// Chat sent while offline is delivered on reconnect; reactions and live voice are not.
static void offline_queue() {
    SignalingServer server;
    CHECK(server.start(port(28221)));
    const std::string code = server.createSession();
    SignalingClient a, b;
    int guests = 0, chats = 0, reactions = 0, frames = 0;
    a.setPeerUpdateCallback([&](bool, int n, const std::vector<std::string>&, const std::string&) { guests = n; });
    a.setRelayChatCallback([&](const auto&...) { ++chats; });
    a.setRelayReactionCallback([&](const auto&...) { ++reactions; });
    a.setRelayVoiceFrameCallback([&](const auto&...) { ++frames; });
    const auto run = [&](int ms, const std::function<bool()>& until) {
        for (int n = 0; n < ms / 5 && !until(); ++n) {
            server.pumpEvents();
            a.pumpEvents();
            b.pumpEvents();
            std::this_thread::sleep_for(5ms);
        }
    };
    a.setHostKey(server.hostKey(code));
    a.connectToServer(url(port(28221)));
    a.joinSession(code, "host", "relay");
    run(3000, [&] { return a.isJoined(); });
    b.connectToServer(url(port(28221)));
    b.joinSession(code, "guest", "relay");
    b.sendRelayReaction("x");
    b.sendRelayVoiceFrame({1, 2, 3});
    b.sendRelayChat("G", "hello", "1");
    run(3000, [&] { return chats > 0 && guests > 0; });
    run(200, [] { return false; });
    CHECK(chats == 1 && reactions == 0 && frames == 0);
    b.sendRelayReaction("x");
    b.sendRelayVoiceFrame({1, 2, 3});
    run(3000, [&] { return reactions > 0 && frames > 0; });
    CHECK(reactions == 1 && frames == 1);
}

static void host_restart() {
    FakePlayer b;
    SyncSession g(&b);
    {
        FakePlayer a;
        SyncSession h(&a);
        host(h, port(28215), "movie");
        join(h, g, port(28215), "movie");
        a.playing = true;
        for (int i = 0; i < 200; ++i) {
            a.t = 100 + i;
            h.notifyLocalAction();
        }
        CHECK(pump({&h, &g}, 3s, [&] { return b.t > 250; }));
        h.disconnectSession();
        pump({&h, &g}, 300ms);
    }
    FakePlayer a;
    a.playing = true;
    a.t = 3000;
    SyncSession h(&a);
    host(h, port(28215), "movie");
    CHECK(pump({&h, &g}, 15s, [&] { return b.t > 2990; }));
}

static void host_new_code() {
    FakePlayer b;
    SyncSession g(&b);
    {
        FakePlayer a;
        SyncSession h(&a);
        host(h, port(28230));
        join(h, g, port(28230), h.sessionCode());
        CHECK(g.hostOnline());
        h.disconnectSession();
        pump({&h, &g}, 300ms);
        CHECK(g.sessionActive() && g.statusText() == "Reconnecting");
    }
    FakePlayer a;
    SyncSession h(&a);
    host(h, port(28230));
    CHECK(pump({&h, &g}, 15s, [&] { return !g.sessionActive(); }));
    CHECK(g.hintText().find("new session") != std::string::npos);
}

static void wrong_code() {
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, port(28216));
    std::string toast;
    g.setActionCallback([&](const std::string& m) { toast = m; });
    g.joinSession(url(port(28216)), "WRNG22");
    CHECK(pump({&h, &g}, 3s, [&] { return !g.sessionActive(); }));
    CHECK(g.hintText().find("No session with that code") == 0);
    CHECK(!toast.empty());
    join(h, g, port(28216), h.sessionCode()); // and the right code still works after
    CHECK(g.hostOnline() && g.hintText().empty());
}

static void leave_host() {
    FakePlayer a, b;
    SyncSession h(&a), other(&b);
    host(h, port(28217));
    host(other, port(28218));
    h.joinSession(url(port(28218)), other.sessionCode());
    CHECK(pump({&h, &other}, 3s, [&] { return h.hostOnline(); }));
    CHECK(!h.isHost());
    auto ws = std::make_shared<rtc::WebSocket>();
    ws->open(url(port(28217)));
    pump({&h, &other}, 1500ms, [&] { return ws->isOpen(); });
    CHECK(!ws->isOpen());
    h.startHostSession(); // hosting again on the same port must work
    CHECK(pump({&h, &other}, 3s, [&] { return h.isHost() && h.signalingState() == "Connected"; }));
}

static std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

static void share() {
    fs::remove_all("test-downloads");
    const std::string name = "\xD9\x81\xDB\x8C\xD9\x84\xD9\x85.srt"; // Persian
    std::string body;
    for (int i = 0; i < 3000000; ++i)
        body.push_back(static_cast<char>((i * 31 + i / 977) & 0xFF));
    std::ofstream(PathFromUtf8(name), std::ios::binary) << body;

    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, port(28219));
    join(h, g, port(28219), h.sessionCode());
    std::string saved;
    int failed = 0;
    int64_t got = 0;
    {
        FakePlayer c;
        SyncSession alone(&c);
        host(alone, port(28228));
        CHECK(!alone.sendSharedFile(name)); // nobody to receive it
    }
    g.setShareProgressCallback([&](const std::string&, const std::string&, const std::string&, const std::string& path,
                                   int64_t, int64_t n, bool, bool done, bool fail) {
        got = n;
        if (done) saved = path;
        if (fail) ++failed;
    });
    const auto offers = [&] { return g.pendingShareOffers(); };
    const auto arrived = [&] { return got == static_cast<int64_t>(body.size()); };

    // Accepted after it finished: nothing in Downloads until then.
    CHECK(h.sendSharedFile(name));
    CHECK(pump({&h, &g}, 10s, arrived));
    pump({&h, &g}, 200ms);
    CHECK(offers().size() == 1 && offers()[0].name == name);
    CHECK(!fs::exists("test-downloads") || fs::is_empty("test-downloads"));
    g.acceptShare(offers()[0].id);
    CHECK(pump({&h, &g}, 3s, [&] { return !saved.empty(); })); // moved by another thread
    CHECK(PathFromUtf8(saved).filename() == PathFromUtf8(name));
    CHECK(slurp(PathFromUtf8(saved)) == body);

    // Accepted before it finished, guest -> host direction reversed, same name.
    got = 0;
    saved.clear();
    CHECK(h.sendSharedFile(name));
    CHECK(pump({&h, &g}, 5s, [&] { return !offers().empty(); }));
    g.acceptShare(offers()[0].id);
    CHECK(pump({&h, &g}, 10s, [&] { return !saved.empty(); }));
    CHECK(Utf8FromPath(PathFromUtf8(saved).filename()) == "\xD9\x81\xDB\x8C\xD9\x84\xD9\x85 (1).srt");

    // Declined: discarded, and the late chunks change nothing.
    CHECK(h.sendSharedFile(name));
    CHECK(pump({&h, &g}, 5s, [&] { return !offers().empty(); }));
    g.declineShare(offers()[0].id);
    pump({&h, &g}, 1s);
    CHECK(failed == 1 && offers().empty());
    CHECK(std::distance(fs::directory_iterator("test-downloads"), {}) == 2);
}

// Joins over a plain socket and then never reads, like a phone that lost its
// connection. (Blocking a library callback instead would stall every connection
// in this process: they share a thread pool.)
static SOCKET stalledGuest(int port, const std::string& code, const std::function<void()>& serve) {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    int rcv = 32 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<char*>(&rcv), sizeof(rcv));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    CHECK(connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    const std::string req = "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    send(s, req.data(), static_cast<int>(req.size()), 0);
    serve();
    const std::string msg = joinMsg("guest", code, "Slow");
    CHECK(msg.size() < 126);
    std::string frame = {static_cast<char>(0x81), static_cast<char>(0x80 | msg.size()), 0, 0, 0, 0};
    frame += msg;
    send(s, frame.data(), static_cast<int>(frame.size()), 0);
    return s;
}

// A guest that stops reading must not make the host buffer the whole file.
static void slow_guest() {
    constexpr int kSize = 60 * 1024 * 1024;
    { std::ofstream f("big.bin", std::ios::binary); f << std::string(kSize, 'x'); }
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, port(28220));
    SOCKET s = stalledGuest(port(28220), h.sessionCode(), [&] { pump({&h}, 500ms); });
    CHECK(pump({&h}, 3s, [&] { return h.guestCount() == 1; }));
    int64_t sent = 0;
    h.setShareProgressCallback([&](const std::string&, const std::string&, const std::string&, const std::string&,
                                   int64_t, int64_t n, bool, bool, bool) { sent = n; });
    CHECK(h.sendSharedFile("big.bin"));
    pump({&h}, 4s);
    std::printf("      host read %.1f MB of %d MB while the guest was stalled\n", sent / 1048576.0, kSize >> 20);
    CHECK(sent > 0 && sent < 10 * 1024 * 1024);
    closesocket(s);
    CHECK(pump({&h}, 15s, [&] { return sent == kSize; })); // guest gone: finishes
}

static void guess_limit() {
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, port(28222));
    join(h, g, port(28222), h.sessionCode());
    auto ws = rawPeer({&h, &g}, port(28222));
    int unknown = 0, blocked = 0;
    ws->onMessage({}, [&](rtc::string s) {
        if (s.find("unknown_code") != std::string::npos) ++unknown;
        if (s.find("too_many_attempts") != std::string::npos) ++blocked;
    });
    for (int i = 0; i < 10; ++i)
        ws->send(joinMsg("guest", "BAD" + std::to_string(i), "X"));
    CHECK(pump({&h, &g}, 3s, [&] { return unknown == 10; }));
    // Blocked now, even with the right code and from a new connection.
    auto again = rawPeer({&h, &g}, port(28222));
    again->onMessage({}, [&](rtc::string s) { if (s.find("too_many_attempts") != std::string::npos) ++blocked; });
    again->send(joinMsg("guest", h.sessionCode(), "X"));
    CHECK(pump({&h, &g}, 3s, [&] { return blocked == 1; }));
    CHECK(h.guestCount() == 1);
    // People already in the session are unaffected, renaming included.
    g.setNickname("Renamed");
    pump({&h, &g}, 300ms);
    CHECK(g.sessionActive() && g.hostOnline() && h.signalingState() == "Connected");
}

// "Let me in without a code" must not be a way to try codes.
static void knock_guess() {
    FakePlayer a;
    SyncSession h(&a);
    host(h, port(28232));
    auto ws = rawPeer({&h}, port(28232));
    int unknown = 0, waiting = 0, blocked = 0;
    ws->onMessage({}, [&](rtc::string s) {
        unknown += s.find("unknown_code") != std::string::npos;
        waiting += s.find("waiting") != std::string::npos || s.find("declined") != std::string::npos;
        blocked += s.find("too_many_attempts") != std::string::npos;
    });
    const auto knock = [](const std::string& code) {
        std::string m = joinMsg("guest", code, "X");
        m.pop_back();
        return m + ",\"knock\":true}";
    };
    for (int i = 0; i < 10; ++i)
        ws->send(knock("BAD" + std::to_string(i)));
    CHECK(pump({&h}, 3s, [&] { return unknown == 10; }));
    ws->send(knock(h.sessionCode()));
    CHECK(pump({&h}, 3s, [&] { return blocked == 1; }));
    CHECK(waiting == 0 && h.guestCount() == 0);
}

static void busy_port() {
    FakePlayer a, b, c;
    SyncSession h1(&a), h2(&b), g(&c);
    host(h1, port(28223));
    std::string toast;
    h2.setActionCallback([&](const std::string& m) { toast = m; });
    host(h2, port(28223)); // same port: must move, not silently share it
    CHECK(h1.hostPort() == port(28223));
    CHECK(h2.hostPort() != 0 && h2.hostPort() != port(28223));
    CHECK(toast.find(std::to_string(port(28223)) + " is unavailable") != std::string::npos);
    CHECK(h2.serverUrl().ends_with(":" + std::to_string(h2.hostPort())));
    g.setNickname("G");
    g.joinSession(h2.serverUrl(), h2.sessionCode());
    CHECK(pump({&h1, &h2, &g}, 3s, [&] { return g.hostOnline() && h2.guestCount() == 1; }));
    h2.disconnectSession();
    CHECK(h2.hostPort() == 0);
}

// Stand-in router: enough UPnP for our calls, recording what was asked of it.
struct FakeRouter {
    SOCKET server = INVALID_SOCKET;
    std::thread thread;
    std::atomic<bool> running{true}, hang{false}, permanentOnly{false}, privateWan{false};
    std::atomic<int> takenPort{0}, mapped{0}, removed{0};

    FakeRouter() {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        server = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<u_short>(port(28290)));
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        CHECK(bind(server, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        listen(server, 8);
        thread = std::thread([this] {
            while (running) {
                SOCKET c = accept(server, nullptr, nullptr);
                if (c == INVALID_SOCKET) break;
                serve(c);
                closesocket(c);
            }
        });
    }
    ~FakeRouter() {
        running = false;
        closesocket(server);
        thread.join();
    }
    static std::string field(const std::string& r, const std::string& name) {
        const size_t a = r.find("<" + name + ">");
        if (a == std::string::npos) return {};
        const size_t from = a + name.size() + 2;
        return r.substr(from, r.find('<', from) - from);
    }
    void serve(SOCKET c) {
        std::string r;
        char buf[4096];
        for (;;) {
            const int n = recv(c, buf, sizeof(buf), 0);
            if (n <= 0) return;
            r.append(buf, n);
            const size_t end = r.find("\r\n\r\n");
            if (end == std::string::npos) continue;
            const size_t len = r.find("Content-Length: ");
            if (len == std::string::npos || r.size() >= end + 4 + std::atoi(r.c_str() + len + 16)) break;
        }
        if (hang)
            std::this_thread::sleep_for(1500ms);
        const std::string type = "urn:schemas-upnp-org:service:WANIPConnection:1";
        std::string body, status = "200 OK";
        const auto fail = [&](int code) {
            status = "500 Internal Server Error";
            body = "<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>" + std::to_string(code) +
                   "</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
        };
        const auto ok = [&](const std::string& action, const std::string& inner) {
            body = "<s:Envelope><s:Body><u:" + action + "Response xmlns:u=\"" + type + "\">" + inner +
                   "</u:" + action + "Response></s:Body></s:Envelope>";
        };
        if (r.rfind("GET", 0) == 0) {
            body = "<?xml version=\"1.0\"?><root><device><deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1"
                   "</deviceType><deviceList><device><deviceList><device><serviceList><service><serviceType>" + type +
                   "</serviceType><controlURL>/ctl</controlURL><eventSubURL>/evt</eventSubURL><SCPDURL>/scpd</SCPDURL>"
                   "</service></serviceList></device></deviceList></device></deviceList></device></root>";
        } else if (r.find("#GetExternalIPAddress") != std::string::npos) {
            ok("GetExternalIPAddress", std::string("<NewExternalIPAddress>") +
                                           (privateWan ? "100.72.1.2" : "8.8.4.4") + "</NewExternalIPAddress>");
        } else if (r.find("#AddPortMapping") != std::string::npos) {
            const int port = std::atoi(field(r, "NewExternalPort").c_str());
            if (port == takenPort) {
                fail(718);
            } else if (permanentOnly && field(r, "NewLeaseDuration") != "0") {
                fail(725);
            } else {
                mapped = port;
                ok("AddPortMapping", "");
            }
        } else if (r.find("#DeletePortMapping") != std::string::npos) {
            removed = std::atoi(field(r, "NewExternalPort").c_str());
            ok("DeletePortMapping", "");
        } else {
            fail(401);
        }
        const std::string out = "HTTP/1.1 " + status + "\r\nContent-Type: text/xml\r\nContent-Length: " +
                                std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        send(c, out.data(), static_cast<int>(out.size()), 0);
    }
};

static void port_mapping() {
    using State = PortMappingStatus::State;
    for (const char* ip : {"8.8.4.4", "100.63.0.1", "100.128.0.1", "172.32.0.1"})
        CHECK(IsPublicIPv4(ip));
    for (const char* ip : {"", "x", "0.0.0.0", "10.1.1.1", "100.64.0.1", "172.16.0.1", "192.168.1.1", "127.0.0.1", "::1"})
        CHECK(!IsPublicIPv4(ip));

    const auto settle = [](uint16_t port) {
        RequestPortMapping(port, {"127.0.0.1"});
        for (int i = 0; i < 1000 && GetPortMappingStatus().state == State::Working; ++i)
            std::this_thread::sleep_for(10ms);
        return GetPortMappingStatus();
    };
    {
        FakeRouter router;
        auto s = settle(4000);
        CHECK(s.state == State::Mapped && s.externalPort == 4000 && s.externalIp == "8.8.4.4");
        // Stop and re-host at once: the old removal must not undo the new mapping.
        ReleasePortMapping();
        router.permanentOnly = true;
        router.takenPort = 5000;
        s = settle(5000);
        CHECK(router.removed == 4000);
        CHECK(s.state == State::Mapped && s.internalPort == 5000 && s.externalPort == 5001 && router.mapped == 5001);
        ReleasePortMapping(3000);
        CHECK(router.removed == 5001 && GetPortMappingStatus().state == State::Idle);

        router.privateWan = true;
        s = settle(6000);
        CHECK(s.state == State::SharedAddress && s.externalIp.empty() && router.mapped == 5001);
        ReleasePortMapping(3000);

        // Leaving while the router is still answering: nothing stays open.
        router.privateWan = false;
        router.hang = true;
        RequestPortMapping(7000, {"127.0.0.1"});
        std::this_thread::sleep_for(200ms);
        ReleasePortMapping(15000);
        CHECK(router.mapped != 7000 || router.removed == 7000);
        CHECK(GetPortMappingStatus().state == State::Idle);
    }
    CHECK(settle(8000).state == State::Failed); // no router at all
}

// Several guests vanish between two frames. Sending to a socket that has just
// closed throws inside the WebSocket library; this used to end the host app.
static void dead_guests() {
    FakePlayer a;
    SyncSession h(&a);
    host(h, port(28224));
    a.playing = true;
    std::vector<std::shared_ptr<rtc::WebSocket>> guests;
    for (int i = 0; i < 6; ++i) {
        guests.push_back(rawPeer({&h}, port(28224)));
        guests.back()->send(joinMsg("guest", h.sessionCode(), "G" + std::to_string(i)));
    }
    CHECK(pump({&h}, 3s, [&] { return h.guestCount() == 6; }));
    for (int i = 1; i < 6; ++i)
        guests[i]->forceClose();
    std::this_thread::sleep_for(400ms); // the host has not looked yet
    h.notifyLocalAction();
    CHECK(pump({&h}, 3s, [&] { return h.guestCount() == 1; }));
    CHECK(h.signalingState() == "Connected");
}

static void bad_url() {
    FakePlayer a;
    SyncSession g(&a);
    for (const char* u : {"ws://127.0.0.1:abc", "ws://127.0.0.1:99999999", "ws://exa mple", "ws://:1", "ws://[::1", "ftp://x", "http://"}) {
        std::printf("      %s\n", u);
        g.joinSession(u, "ABCDEF");
        pump({&g}, 60ms);
    }
    CHECK(true);
    // Nobody there: say so and stop, rather than sitting in a dead session.
    std::string toast;
    g.setActionCallback([&](const std::string& m) { toast = m; });
    g.joinSession("ws://127.0.0.1:28999", "ABCDEF");
    CHECK(pump({&g}, 20s, [&] { return !g.sessionActive(); }));
    CHECK(g.hintText().find("Could not reach the host") == 0 && !toast.empty());
    toast.clear();
    g.joinSession("ws://:1", "ABCDEF");
    CHECK(!g.sessionActive() && toast.find("not valid") != std::string::npos);
    // Leaving on purpose is not an error.
    FakePlayer b;
    SyncSession h(&b);
    host(h, port(28229));
    join(h, g, port(28229), h.sessionCode());
    toast.clear();
    g.disconnectSession();
    pump({&h, &g}, 200ms);
    CHECK(toast.empty() && g.hintText().empty());
}

// The join box only types capitals, so codes and passwords ignore case.
static void password_case() {
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, port(28225), "Movie Night");
    join(h, g, port(28225), "MOVIE NIGHT");
    CHECK(g.hostOnline() && h.guestCount() == 1);
    g.disconnectSession();
    std::string lower = h.sessionCode();
    for (char& c : lower) c = static_cast<char>(std::tolower(c));
    join(h, g, port(28225), lower);
    CHECK(g.hostOnline());
}

// One offer per guest: a newcomer must not re-prompt everyone already watching.
static void url_offers() {
    FakePlayer a, b, c;
    SyncSession h(&a), g1(&b), g2(&c);
    host(h, port(28226));
    join(h, g1, port(28226), h.sessionCode());
    int o1 = 0, o2 = 0;
    g1.setOpenUrlCallback([&](const std::string&) { ++o1; });
    g2.setOpenUrlCallback([&](const std::string&) { ++o2; });
    h.setLocalFileInfo(1, 0, "url:https://x/v.mp4");
    h.shareOpenUrl("https://x/v.mp4");
    CHECK(pump({&h, &g1}, 3s, [&] { return o1 == 1; }));
    g2.setNickname("G2");
    g2.joinSession(url(port(28226)), h.sessionCode());
    CHECK(pump({&h, &g1, &g2}, 3s, [&] { return o2 == 1; }));
    pump({&h, &g1, &g2}, 300ms);
    CHECK(o1 == 1);
    h.shareOpenUrl("https://x/v.mp4"); // the host opening it again does ask again
    CHECK(pump({&h, &g1, &g2}, 3s, [&] { return o1 == 2 && o2 == 2; }));
    // Host again while the stream still plays: new guests still get the link.
    h.disconnectSession();
    g1.disconnectSession();
    g2.disconnectSession();
    h.startHostSession(); // not host(): that would load a local file instead
    CHECK(pump({&h}, 3s, [&] { return h.signalingState() == "Connected"; }));
    join(h, g1, port(28226), h.sessionCode());
    CHECK(pump({&h, &g1}, 3s, [&] { return o1 == 3; }));
    pump({&h, &g1}, 200ms);
    CHECK(o1 == 3);
}

// 1.x may be installed next to us: its folder is not ours to write to.
static void own_folder() {
    CHECK(SyncPlayLog::LogFilePath().parent_path() == fs::temp_directory_path() / "SyncPlay2-test");
    _putenv_s("SYNCPLAY_DATA_DIR", Utf8FromPath(fs::absolute("data")).c_str());
    CHECK(SyncPlayLog::LogFilePath() == fs::absolute("data") / "syncplay.log" && fs::exists("data"));
    SyncPlayLog::SetEnabled(true);
    LogInfo("test") << "hello" << std::endl;
    SyncPlayLog::SetEnabled(false);
    CHECK(slurp("data/syncplay.log").find("hello") != std::string::npos);
}

// A fast guest shares a big file while another guest is stuck: the host must ask
// the sender to wait instead of holding the file in memory.
static void share_flow() {
    SignalingServer server;
    CHECK(server.start(port(28227)));
    const std::string code = server.createSession();
    SignalingClient sender;
    int guests = 0, sent = 0;
    size_t worst = 0;
    bool wasPaused = false, sharing = false;
    sender.setPeerUpdateCallback([&](bool, int n, const std::vector<std::string>&, const std::string&) { guests = n; });
    sender.connectToServer(url(port(28227)));
    sender.joinSession(code, "guest", "relay");
    const std::vector<uint8_t> chunk(32 * 1024, 'x');
    constexpr int kChunks = 1900; // ~80 MB on the wire
    const auto step = [&](std::chrono::milliseconds max, const std::function<bool()>& until) {
        const auto end = std::chrono::steady_clock::now() + max;
        while (std::chrono::steady_clock::now() < end && !until()) {
            server.pumpEvents();
            sender.pumpEvents();
            for (int i = 0; i < 16 && sharing && sent < kChunks && !sender.sharePaused() &&
                            sender.bufferedAmount() < 64 * 1024; ++i)
                sender.sendShareChunk("id", sent++, chunk);
            wasPaused |= sender.sharePaused();
            worst = std::max(worst, server.shareBacklogBytes());
            std::this_thread::sleep_for(2ms);
        }
    };
    const auto never = [] { return false; };
    SOCKET slow = stalledGuest(port(28227), code, [&] { step(500ms, never); });
    step(3s, [&] { return guests == 2; });
    CHECK(guests == 2);
    sharing = true;
    step(4s, never);
    std::printf("      sent %d of %d chunks, host held at most %.1f MB\n", sent, kChunks, worst / 1048576.0);
    CHECK(wasPaused && sent < kChunks && worst < 16 * 1024 * 1024);
    std::thread reader([&] { // the slow guest recovers: the transfer continues
        std::vector<char> buf(1 << 20);
        while (recv(slow, buf.data(), static_cast<int>(buf.size()), 0) > 0) {}
    });
    step(20s, [&] { return sent == kChunks && server.shareBacklogBytes() == 0; });
    CHECK(sent == kChunks && worst < 16 * 1024 * 1024);
    closesocket(slow);
    reader.join();
}

// A paused host repeats its state, without disturbing guests that are fine.
static void pause_repeat() {
    FakePlayer a, missed, off, starved;
    SyncSession h(&a), g1(&missed), g2(&off), g3(&starved);
    host(h, port(28231));
    a.t = 100;
    for (auto* g : {&g1, &g2, &g3})
        join(h, *g, port(28231), h.sessionCode());
    const Sessions all{&h, &g1, &g2, &g3};
    h.notifyLocalAction();
    CHECK(pump(all, 3s, [&] { return missed.t == 100 && off.t == 100 && starved.t == 100; }));
    pump(all, 300ms);
    missed.playing = true; // as if the pause never arrived
    missed.t = 130;
    off.t = 100.2; // its seek landed slightly off target
    off.seeks = 0;
    g3.setLocalBuffering(true);
    starved.t = 90;
    starved.seeks = 0;
    CHECK(pump(all, 7s, [&] { return !missed.playing && missed.t == 100; }));
    pump(all, 5500ms); // at least one more repeat
    CHECK(off.seeks == 0);
    CHECK(starved.seeks == 0);
    g3.setLocalBuffering(false);
    CHECK(starved.t == 100 && starved.seeks == 1);
    a.t = a.dur = 0; // the host pressed stop
    pump(all, 5500ms);
    CHECK(missed.t == 100);
}

#include "session_cases_v2.h"
#include "session_attacks.h"

using Case = std::pair<const char*, void (*)()>;
static const Case kCases[] = {
    // the longest first, so that they do not end alone
    {"attack_join_flood", attack_join_flood},
    {"attack_share_memory", attack_share_memory},
    {"attack_one_silent", attack_one_silent},
    {"attack_nested_chat", attack_nested_chat},
    {"attack_nested_hello", attack_nested_hello},
    {"attack_removed_returns", attack_removed_returns},
    {"attack_removed_1x", attack_removed_1x},
    {"attack_away_takeover", attack_away_takeover},
    {"attack_foreign_share", attack_foreign_share},
    {"attack_idle_slots", attack_idle_slots},
    {"attack_big_chat", attack_big_chat},
    {"attack_share_slots", attack_share_slots},
    {"attack_plain_clock", attack_plain_clock},
    {"attack_parallel_guess", attack_parallel_guess},
    {"attack_innocent_out", attack_innocent_out},
    {"malformed", malformed}, {"spoof", spoof}, {"takeover", takeover}, {"host_blip", host_blip},
    {"offline_queue", offline_queue}, {"host_restart", host_restart}, {"wrong_code", wrong_code},
    {"host_new_code", host_new_code}, {"leave_host", leave_host}, {"share", share},
    {"slow_guest", slow_guest}, {"guess_limit", guess_limit}, {"knock_guess", knock_guess}, {"busy_port", busy_port},
    {"port_mapping", port_mapping}, {"dead_guests", dead_guests}, {"bad_url", bad_url},
    {"password_case", password_case}, {"url_offers", url_offers},
    {"share_flow", share_flow}, {"pause_repeat", pause_repeat},
    // 2.0
    {"people", people}, {"who_did_it", who_did_it}, {"old_host", old_host}, {"old_guest", old_guest}, {"knocks", knocks},
    {"code_only", code_only}, {"host_closes", host_closes}, {"join_text", join_text}, {"steady_lan", steady_lan},
    {"steady_net", steady_net}, {"steady_bad", steady_bad}, {"own_folder", own_folder}, {"countdown", countdown},
    {"wait_for_all", wait_for_all}, {"wait_limit", wait_limit}, {"wait_other_film", wait_other_film}, {"shorter_copy", shorter_copy}, {"host_film", host_film},
    {"eight_guests", eight_guests}, {"big_share", big_share}, {"half_open", half_open}, {"comes_back", comes_back},
    {"fuzz", fuzz}, {"storm", storm},
};

// Runs every case in a process and folder of its own, a few at a time.
static int runAll() {
    struct Running {
        const char* name;
        PROCESS_INFORMATION process;
        fs::path log;
        std::chrono::steady_clock::time_point start;
    };
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const fs::path base = fs::current_path() / ("session-tests-" + std::to_string(GetCurrentProcessId()));
    // Children never outlive this process, whatever ends it.
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    const auto started = std::chrono::steady_clock::now();
    std::vector<Running> running;
    size_t next = 0;
    int failed = 0;
    const size_t atOnce = std::max(4u, std::thread::hardware_concurrency() / 2);
    while (next < std::size(kCases) || !running.empty()) {
        while (next < std::size(kCases) && running.size() < atOnce) {
            const char* name = kCases[next++].first;
            const fs::path dir = base / name;
            fs::create_directories(dir);
            Running r{name, {}, dir / "log.txt", std::chrono::steady_clock::now()};
            SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
            const HANDLE log = CreateFileW(r.log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit,
                                           CREATE_ALWAYS, 0, nullptr);
            STARTUPINFOW startup{sizeof(startup)};
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = startup.hStdError = log;
            std::wstring command = L"\"" + std::wstring(exe) + L"\" " + WideFromUtf8(name);
            if (CreateProcessW(exe, command.data(), nullptr, nullptr, TRUE,
                               CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &startup, &r.process)) {
                AssignProcessToJobObject(job, r.process.hProcess);
                ResumeThread(r.process.hThread);
                running.push_back(r);
            } else {
                std::printf("FAIL  %s: could not start\n", name);
                ++failed;
            }
            CloseHandle(log);
        }
        std::this_thread::sleep_for(20ms);
        std::erase_if(running, [&](const Running& r) {
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - r.start).count();
            DWORD code = STILL_ACTIVE;
            GetExitCodeProcess(r.process.hProcess, &code);
            if (code == STILL_ACTIVE && seconds < 60)
                return false;
            if (code == STILL_ACTIVE)
                TerminateProcess(r.process.hProcess, 1);
            CloseHandle(r.process.hThread);
            CloseHandle(r.process.hProcess);
            std::printf("%s  %-18s %5.1f s%s\n", code == 0 ? "ok  " : "FAIL", r.name, seconds,
                        code == STILL_ACTIVE ? "  (took too long)" : code > 1 ? "  (crashed)" : "");
            if (code != 0) {
                ++failed;
                std::ifstream log(r.log);
                std::string line;
                while (std::getline(log, line))
                    std::printf("        %s\n", line.c_str());
            }
            return true;
        });
    }
    std::error_code ec;
    if (failed == 0 || GetEnvironmentVariableW(L"SYNCPLAY_TEST_LOG", nullptr, 0) == 0)
        fs::remove_all(base, ec);
    std::printf("%d of %zu failed, %.0f s\n", failed, std::size(kCases),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    return failed;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // never a dialog
    _putenv_s("SYNCPLAY_TEST", "1"); // before anything reads it
    _putenv_s("SYNCPLAY_DATA_DIR", "");
    _putenv_s("SYNCPLAY_TEST_ROUTER", ("http://127.0.0.1:" + std::to_string(port(28290)) + "/desc.xml").c_str());
    if (argc < 2)
        return runAll() ? 1 : 0;
    if (GetEnvironmentVariableW(L"SYNCPLAY_TEST_LOG", nullptr, 0) > 0 && // to look into one case
        std::string(argv[1]) != "own_folder") {
        _putenv_s("SYNCPLAY_DATA_DIR", Utf8FromPath(fs::current_path()).c_str());
        SyncPlayLog::SetEnabled(true);
    }
    for (int i = 1; i < argc; ++i) {
        const auto found = std::find_if(std::begin(kCases), std::end(kCases),
                                        [&](const Case& c) { return std::string(c.first) == argv[i]; });
        if (found == std::end(kCases)) {
            std::printf("FAIL  no case called %s\n", argv[i]);
            ++g_failed;
            continue;
        }
        try {
            found->second();
        } catch (const std::exception& e) {
            std::printf("FAIL  exception: %s\n", e.what());
            ++g_failed;
        }
    }
    std::_Exit(g_failed == 0 ? 0 : 1);
}
