// End-to-end checks for the relay and session layer, over loopback only.
// Usage: session_tests <case>. Each case uses its own port so they can run in
// parallel; exit code 0 = pass. Ports sit below 49152 on purpose: Windows reserves
// random blocks of the dynamic range above it.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <rtc/rtc.hpp>

#include "core/port_mapping.h"
#include "core/utf.h"
#include "network/voice_queue.h"
#include "sync/sync_session.h"
#include "ui/app_state.h"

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

using Sessions = std::vector<SyncSession*>;
static bool pump(const Sessions& all, std::chrono::milliseconds max,
                 const std::function<bool()>& until = {}) {
    const auto end = std::chrono::steady_clock::now() + max;
    while (std::chrono::steady_clock::now() < end) {
        for (auto* s : all)
            s->tick();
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
    host(h, 28211);
    auto ws = rawPeer({&h}, 28211);
    for (const char* m : {"{\"type\":1}", "[]", "nope", "{\"type\":\"join\",\"code\":5}", "{\"type\":\"chat\"}"})
        ws->send(std::string(m));
    ws->send(joinMsg("guest", h.sessionCode(), std::string(63, 'a') + "\xD8\xB9"));
    CHECK(pump({&h}, 3s, [&] { return h.guestCount() == 1; }));
    CHECK(h.signalingState() == "Connected");
}

static void spoof() {
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, 28212);
    a.playing = true;
    a.t = b.t = 1000;
    join(h, g, 28212, h.sessionCode());
    auto ws = rawPeer({&h, &g}, 28212);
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
    host(h, 28213);
    auto ws = rawPeer({&h}, 28213);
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
    CHECK(server.start(28214));
    const std::string code = server.createSession();
    for (int i = 0; i < 2; ++i) {
        SignalingClient c;
        bool online = false, refused = false;
        c.setPeerUpdateCallback([&](bool hostOn, int, const std::vector<std::string>&, const std::string&) { online = hostOn; });
        c.setJoinErrorCallback([&](const std::string&) { refused = true; });
        c.setHostKey(server.hostKey(code));
        c.connectToServer(url(28214));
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
    CHECK(server.start(28221));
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
    a.connectToServer(url(28221));
    a.joinSession(code, "host", "relay");
    run(3000, [&] { return a.isJoined(); });
    b.connectToServer(url(28221));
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
        host(h, 28215, "movie");
        join(h, g, 28215, "movie");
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
    host(h, 28215, "movie");
    CHECK(pump({&h, &g}, 15s, [&] { return b.t > 2990; }));
}

static void host_new_code() {
    FakePlayer b;
    SyncSession g(&b);
    {
        FakePlayer a;
        SyncSession h(&a);
        host(h, 28230);
        join(h, g, 28230, h.sessionCode());
        CHECK(g.hostOnline());
        h.disconnectSession();
        pump({&h, &g}, 300ms);
        CHECK(g.sessionActive() && g.statusText() == "Reconnecting");
    }
    FakePlayer a;
    SyncSession h(&a);
    host(h, 28230);
    CHECK(pump({&h, &g}, 15s, [&] { return !g.sessionActive(); }));
    CHECK(g.hintText().find("new session") != std::string::npos);
}

static void wrong_code() {
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, 28216);
    std::string toast;
    g.setActionCallback([&](const std::string& m) { toast = m; });
    g.joinSession(url(28216), "WRNG22");
    CHECK(pump({&h, &g}, 3s, [&] { return !g.sessionActive(); }));
    CHECK(g.hintText().find("No session with that code") == 0);
    CHECK(!toast.empty());
    join(h, g, 28216, h.sessionCode()); // and the right code still works after
    CHECK(g.hostOnline() && g.hintText().empty());
}

static void leave_host() {
    FakePlayer a, b;
    SyncSession h(&a), other(&b);
    host(h, 28217);
    host(other, 28218);
    h.joinSession(url(28218), other.sessionCode());
    CHECK(pump({&h, &other}, 3s, [&] { return h.hostOnline(); }));
    CHECK(!h.isHost());
    auto ws = std::make_shared<rtc::WebSocket>();
    ws->open(url(28217));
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
    host(h, 28219);
    join(h, g, 28219, h.sessionCode());
    std::string saved;
    int failed = 0;
    int64_t got = 0;
    {
        FakePlayer c;
        SyncSession alone(&c);
        host(alone, 28228);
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
    host(h, 28220);
    SOCKET s = stalledGuest(28220, h.sessionCode(), [&] { pump({&h}, 500ms); });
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
    host(h, 28222);
    join(h, g, 28222, h.sessionCode());
    auto ws = rawPeer({&h, &g}, 28222);
    int unknown = 0, blocked = 0;
    ws->onMessage({}, [&](rtc::string s) {
        if (s.find("unknown_code") != std::string::npos) ++unknown;
        if (s.find("too_many_attempts") != std::string::npos) ++blocked;
    });
    for (int i = 0; i < 10; ++i)
        ws->send(joinMsg("guest", "BAD" + std::to_string(i), "X"));
    CHECK(pump({&h, &g}, 3s, [&] { return unknown == 10; }));
    // Blocked now, even with the right code and from a new connection.
    auto again = rawPeer({&h, &g}, 28222);
    again->onMessage({}, [&](rtc::string s) { if (s.find("too_many_attempts") != std::string::npos) ++blocked; });
    again->send(joinMsg("guest", h.sessionCode(), "X"));
    CHECK(pump({&h, &g}, 3s, [&] { return blocked == 1; }));
    CHECK(h.guestCount() == 1);
    // People already in the session are unaffected, renaming included.
    g.setNickname("Renamed");
    pump({&h, &g}, 300ms);
    CHECK(g.sessionActive() && g.hostOnline() && h.signalingState() == "Connected");
}

static void busy_port() {
    FakePlayer a, b, c;
    SyncSession h1(&a), h2(&b), g(&c);
    host(h1, 28223);
    std::string toast;
    h2.setActionCallback([&](const std::string& m) { toast = m; });
    host(h2, 28223); // same port: must move, not silently share it
    CHECK(h1.hostPort() == 28223);
    CHECK(h2.hostPort() != 0 && h2.hostPort() != 28223);
    CHECK(toast.find("28223 is unavailable") != std::string::npos);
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
        addr.sin_port = htons(28290);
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
    host(h, 28224);
    a.playing = true;
    std::vector<std::shared_ptr<rtc::WebSocket>> guests;
    for (int i = 0; i < 6; ++i) {
        guests.push_back(rawPeer({&h}, 28224));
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
    host(h, 28229);
    join(h, g, 28229, h.sessionCode());
    toast.clear();
    g.disconnectSession();
    pump({&h, &g}, 200ms);
    CHECK(toast.empty() && g.hintText().empty());
}

// The join box only types capitals, so codes and passwords ignore case.
static void password_case() {
    FakePlayer a, b;
    SyncSession h(&a), g(&b);
    host(h, 28225, "Movie Night");
    join(h, g, 28225, "MOVIE NIGHT");
    CHECK(g.hostOnline() && h.guestCount() == 1);
    g.disconnectSession();
    std::string lower = h.sessionCode();
    for (char& c : lower) c = static_cast<char>(std::tolower(c));
    join(h, g, 28225, lower);
    CHECK(g.hostOnline());
}

// One offer per guest: a newcomer must not re-prompt everyone already watching.
static void url_offers() {
    FakePlayer a, b, c;
    SyncSession h(&a), g1(&b), g2(&c);
    host(h, 28226);
    join(h, g1, 28226, h.sessionCode());
    int o1 = 0, o2 = 0;
    g1.setOpenUrlCallback([&](const std::string&) { ++o1; });
    g2.setOpenUrlCallback([&](const std::string&) { ++o2; });
    h.setLocalFileInfo(1, 0, "url:https://x/v.mp4");
    h.shareOpenUrl("https://x/v.mp4");
    CHECK(pump({&h, &g1}, 3s, [&] { return o1 == 1; }));
    g2.setNickname("G2");
    g2.joinSession(url(28226), h.sessionCode());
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
    join(h, g1, 28226, h.sessionCode());
    CHECK(pump({&h, &g1}, 3s, [&] { return o1 == 3; }));
    pump({&h, &g1}, 200ms);
    CHECK(o1 == 3);
}

static void voice_delay() {
    VoiceQueue q;
    q.setLimits(800, 2400); // 80 / 250 ms at 10 bytes per ms
    uint8_t out[4000];
    for (int i = 0; i < 24; ++i)
        q.push(std::vector<uint8_t>(100, static_cast<uint8_t>(i)));
    CHECK(q.bytes() == 2400);
    CHECK(q.pop(out, 150) == 150 && out[0] == 0 && out[149] == 1);
    // A burst after a stall: old audio goes, the newest stays.
    for (int i = 24; i < 60; ++i)
        q.push(std::vector<uint8_t>(100, static_cast<uint8_t>(i)));
    CHECK(q.bytes() <= 2400 && q.bytes() >= 800);
    const size_t n = q.pop(out, sizeof(out));
    CHECK(out[n - 1] == 59 && q.bytes() == 0 && q.pop(out, 10) == 0);
    q.push(std::vector<uint8_t>(101, 7)); // odd sizes never split a sample
    CHECK(q.bytes() == 100);
    q.push(std::vector<uint8_t>(1, 7));
    CHECK(q.bytes() == 100);
    q.push(std::vector<uint8_t>(9999, 7));
    CHECK(q.bytes() % 2 == 0 && q.bytes() <= 2400);
}

// A fast guest shares a big file while another guest is stuck: the host must ask
// the sender to wait instead of holding the file in memory.
static void share_flow() {
    SignalingServer server;
    CHECK(server.start(28227));
    const std::string code = server.createSession();
    SignalingClient sender;
    int guests = 0, sent = 0;
    size_t worst = 0;
    bool wasPaused = false, sharing = false;
    sender.setPeerUpdateCallback([&](bool, int n, const std::vector<std::string>&, const std::string&) { guests = n; });
    sender.connectToServer(url(28227));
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
    SOCKET slow = stalledGuest(28227, code, [&] { step(500ms, never); });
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
    host(h, 28231);
    a.t = 100;
    for (auto* g : {&g1, &g2, &g3})
        join(h, *g, 28231, h.sessionCode());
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

static void config() {
    const fs::path base = fs::absolute("cfg");
    fs::remove_all(base);
    fs::create_directories(base);
    _wputenv_s(L"APPDATA", base.c_str());
    AppState a;
    strcpy_s(a.nickname, "Amir");
    a.recentMedia.push_back({"x", 1, 2, 3, "bad\xD8"});
    save_config(a, 50, 1);
    AppState b;
    float volume = 0;
    load_config(b, &volume);
    CHECK(std::string(b.nickname) == "Amir" && volume == 50 && b.recentMedia.size() == 1);
    CHECK(!fs::exists(config_path().parent_path() / "config.json.tmp"));

    std::ofstream(config_path()) << "{\"signalingPort\":\"oops\",\"nickname\":7,\"voiceEnabled\":true}";
    AppState c;
    load_config(c);
    CHECK(c.signalingPort == 49152);
    CHECK(c.voiceEnabled && c.nickname[0] == '\0');

    const fs::path odd = base / L"\u0639\u0644\u06CC \u65E5\u672C";
    _wputenv_s(L"APPDATA", odd.c_str());
    save_config(a, 50, 1);
    CHECK(fs::exists(odd / "SyncPlay" / "config.json"));
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::pair<const char*, void (*)()> cases[] = {
        {"malformed", malformed}, {"spoof", spoof}, {"takeover", takeover},
        {"host_blip", host_blip}, {"offline_queue", offline_queue}, {"host_restart", host_restart}, {"wrong_code", wrong_code}, {"host_new_code", host_new_code},
        {"leave_host", leave_host}, {"share", share}, {"slow_guest", slow_guest}, {"config", config},
        {"guess_limit", guess_limit}, {"busy_port", busy_port}, {"port_mapping", port_mapping},
        {"dead_guests", dead_guests}, {"bad_url", bad_url}, {"password_case", password_case}, {"url_offers", url_offers},
        {"voice_delay", voice_delay}, {"share_flow", share_flow},
        {"pause_repeat", pause_repeat}};
    bool ran = false;
    for (const auto& [name, fn] : cases) {
        if (argc > 1 && std::string(argv[1]) == name) {
            ran = true;
            try {
                fn();
            } catch (const std::exception& e) {
                std::printf("FAIL  exception: %s\n", e.what());
                ++g_failed;
            }
        }
    }
    std::_Exit(ran && g_failed == 0 ? 0 : 1);
}
