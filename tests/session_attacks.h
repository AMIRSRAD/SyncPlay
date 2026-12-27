// What a hostile guest, stranger or bad line can do to a room. Each of these once worked.
#pragma once
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

static double privateMb() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof(m));
    return m.PrivateUsage / 1048576.0;
}
static int number(const char* name, int otherwise) {
    char v[32]{};
    return GetEnvironmentVariableA(name, v, sizeof(v)) ? atoi(v) : otherwise;
}
static SOCKET plainTcp(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.2", &a.sin_addr); // not the friend's address
    bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    a.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) { closesocket(s); return INVALID_SOCKET; }
    return s;
}

// A guest's chat message with nested brackets.
static void attack_nested_chat() {
    Person h("H");
    openRoom(h.s, port(1));
    OldGuest g({&h.s}, port(1), h.s.sessionCode(), "Evil");
    const int depth = number("DEPTH", 100000);
    const std::string m = "{\"type\":\"chat\",\"text\":\"hi\",\"x\":" + std::string(depth, '[') + std::string(depth, ']') + "}";
    std::printf("      depth %d, %zu bytes\n", depth, m.size());
    g.ws->send(m);
    pump({&h.s}, 2s);
    std::printf("ok    the host is still alive, chats %zu\n", h.chats.size());
}

// The same before joining, in the hello of the encryption.
static void attack_nested_hello() {
    Person h("H");
    openRoom(h.s, port(1));
    auto ws = rawPeer({&h.s}, port(1));
    const int depth = number("DEPTH", 100000);
    const char* field = number("SID", 0) ? "sid" : "v";
    ws->send("{\"type\":\"hello\",\"" + std::string(field) + "\":" + (number("SID", 0) ? "" : "") + std::string(depth, '[') + std::string(depth, ']') +
             (number("SID", 0) ? ",\"v\":1" : "") + "}");
    pump({&h.s}, 1s);
    std::printf("ok    the host is still alive after a hello of depth %d\n", depth);
}

// Removed, then the app is started again (a new SyncSession, as after a restart).
static void attack_removed_returns() {
    Person h("H");
    openRoom(h.s, port(1));
    const std::string code = h.s.sessionCode();
    {
        Person g("Evil");
        const Sessions all{&h.s, &g.s};
        enter(all, g.s, port(1), code);
        h.s.removePeer(h.sees("Evil")->pid);
        CHECK(pump(all, 3s, [&] { return !g.s.sessionActive() && h.s.guestCount() == 0; }));
        CHECK(g.s.lastErrorReason() == "removed");
    }
    CHECK(h.s.sessionCode() != code); // the removed one knows the old one
    Person again("Evil");
    const Sessions all{&h.s, &again.s};
    again.s.joinSession(url(port(1)), code);
    pump(all, 4s, [&] { return again.s.hostOnline(); });
    std::printf("      host online for the removed one: %d, guests %d\n", again.s.hostOnline(), h.s.guestCount());
    CHECK(!again.s.hostOnline());
}
static void attack_removed_1x() {
    Person h("H");
    openRoom(h.s, port(1));
    const std::string code = h.s.sessionCode();
    {
        OldGuest g({&h.s}, port(1), code, "Old");
        h.s.removePeer(h.sees("Old")->pid);
        CHECK(pump({&h.s}, 3s, [&] { return h.s.guestCount() == 0; }));
    }
    auto ws = rawPeer({&h.s}, port(1));
    ws->send(joinMsg("guest", code, "Old")); // what 1.3.x sends when it reconnects
    pump({&h.s}, 2s, [&] { return h.s.guestCount() == 1; });
    CHECK(h.s.guestCount() == 0);
}

// Somebody takes the id of a person who lost the connection, and gets that person banned.
static void attack_away_takeover() {
    Person h("H"), a("Amir");
    const Sessions all{&h.s, &a.s};
    openRoom(h.s, port(1));
    NoisyRoad road(port(1), 1, 1);
    enter(all, a.s, road.here, h.s.sessionCode());
    const std::string pid = h.sees("Amir")->pid;
    road.refuse = true;
    road.cut();
    CHECK(pump(all, 5s, [&] { return h.sees("Amir") && h.sees("Amir")->away; }));
    auto evil = rawPeer(all, port(1));
    evil->send(json{{"type", "join"}, {"role", "guest"}, {"code", h.s.sessionCode()}, {"name", "Amir"},
                    {"caps", {"v2"}}, {"pid", pid}}.dump()); // no pidKey: nothing proves it
    pump(all, 2s, [&] { return h.sees("Amir") && !h.sees("Amir")->away; });
    const auto now = h.sees("Amir");
    std::printf("      Amir is shown as here: %d, with his id: %d\n", now && !now->away, now && now->pid == pid);
    CHECK(!(now && !now->away && now->pid == pid));
    road.refuse = false;
    pump(all, 15s, [&] { return (a.s.signalingState() == "Connected" && a.s.hostOnline()) || !a.s.sessionActive(); });
    std::printf("      the real Amir: online %d, reason \"%s\"\n", a.s.hostOnline(), a.s.lastErrorReason().c_str());
    CHECK(a.s.sessionActive() && a.s.hostOnline());
}

// A guest ends somebody else's transfer.
static void attack_foreign_share() {
    { std::ofstream f("mine.bin", std::ios::binary); f << std::string(60 * 1024 * 1024, 'x'); }
    Person h("H"), a("A");
    openRoom(h.s, port(1));
    const Sessions all{&h.s, &a.s};
    enter(all, a.s, port(1), h.s.sessionCode());
    OldGuest evil(all, port(1), h.s.sessionCode(), "Evil");
    int failed = 0;
    int64_t got = 0;
    h.s.setShareProgressCallback([&](const std::string&, const std::string&, const std::string&, const std::string&,
                                     int64_t, int64_t n, bool out, bool, bool fail) { if (!out) { got = n; failed += fail; } });
    CHECK(a.s.sendSharedFile("mine.bin"));
    CHECK(pump(all, 5s, [&] { return evil.has("share_meta"); }));
    evil.send({{"type", "share_done"}, {"id", evil.last("share_meta")["id"]}, {"sha1", ""}});
    pump(all, 5s, [&] { return failed > 0; });
    std::printf("      A's file at the host: failed %d, %.1f MB had arrived\n", failed, got / 1048576.0);
    CHECK(failed == 0);
}

// 256 connections that say nothing.
static void attack_idle_slots() {
    Person h("H"), g("G");
    const Sessions all{&h.s, &g.s};
    openRoom(h.s, port(1));
    std::vector<SOCKET> idle;
    for (int i = 0; i < 260; ++i) {
        idle.push_back(plainTcp(port(1)));
        if (i % 16 == 0) pump({&h.s}, 10ms);
    }
    pump({&h.s}, 1s);
    const double start = ms();
    g.s.joinSession(url(port(1)), h.s.sessionCode());
    pump(all, 12s, [&] { return g.s.hostOnline(); });
    std::printf("      260 silent connections; a friend with the code got in: %d after %.0f ms\n", g.s.hostOnline(), ms() - start);
    CHECK(g.s.hostOnline());
    for (SOCKET s : idle) closesocket(s);
}

// Joins without end on one connection, from somebody without the code.
static void attack_join_flood() {
    const double t0 = ms();
    const auto at = [&](const char* what) { std::printf("      %6.1f s  %s\n", (ms() - t0) / 1000, what); };
    SOCKET s = INVALID_SOCKET;
    {
        Person h("H");
        openRoom(h.s, port(1));
        pump({&h.s}, 300ms);
        s = plainTcp(port(1));
        const std::string req = "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
        send(s, req.data(), static_cast<int>(req.size()), 0);
        pump({&h.s}, 300ms);
        const std::string m = joinMsg("guest", "WRONG", "x");
        std::string frame = {static_cast<char>(0x81), static_cast<char>(0x80 | m.size()), 0, 0, 0, 0};
        frame += m;
        std::string many;
        for (int i = 0; i < 1000; ++i) many += frame;
        const int blocks = number("COUNT", 300);
        std::atomic<int> sent{0};
        std::atomic<bool> stop{false}, closed{false};
        const bool reads = number("READS", 1);
        std::thread reader([&] {
            char buf[65536];
            while (reads && recv(s, buf, sizeof(buf), 0) > 0) {}
            if (reads) closed = true;
        });
        std::thread sender([&] {
            for (int i = 0; i < blocks && !stop; ++i)
                if (send(s, many.data(), static_cast<int>(many.size()), 0) <= 0) break; else sent += 1000;
        });
        g_longestTick = 0;
        const double mb = privateMb();
        double most = 0;
        const double end = ms() + 10000;
        while (ms() < end) { pump({&h.s}, 100ms); most = std::max(most, privateMb() - mb); }
        std::printf("      %d joins accepted in 10 s, longest tick %.0f ms, memory +%.0f MB, closed by the host: %d\n", sent.load(), g_longestTick, most, closed.load());
        CHECK(closed);
        CHECK(g_longestTick < 100);
        stop = true;
        shutdown(s, SD_BOTH);
        sender.join();
        reader.join();
        at("attacker gone");
        const double before = ms();
        h.s.disconnectSession();
        h.s.tick();
        std::printf("      leaving the room took %.0f ms\n", ms() - before);
    }
    at("session destroyed");
    closesocket(s);
}

// Chat with an unknown big field, to a guest that does not read.
static void attack_big_chat() {
    Person h("H");
    openRoom(h.s, port(1));
    const SOCKET slow = stalledGuest(port(1), h.s.sessionCode(), [&] { pump({&h.s}, 500ms); });
    CHECK(pump({&h.s}, 3s, [&] { return h.s.guestCount() == 1; }));
    OldGuest evil({&h.s}, port(1), h.s.sessionCode(), "Evil");
    const std::string m = json{{"type", "chat"}, {"text", "hi"}, {"x", std::string(200 * 1024, 'x')}}.dump();
    const double mb = privateMb();
    for (int i = 0; i < 200; ++i) { evil.ws->send(m); if (i % 10 == 9) pump({&h.s}, 30ms); }
    pump({&h.s}, 3s);
    std::printf("      200 chats of 2 letters: host +%.0f MB for one guest that does not read; %zu shown\n", privateMb() - mb, h.chats.size());
    CHECK(privateMb() - mb < 10);
    closesocket(slow);
}

// Share data to a guest that does not read, from one that ignores share_flow.
static void attack_share_memory() {
    Person h("H");
    openRoom(h.s, port(1));
    std::vector<SOCKET> slow;
    for (int i = 0; i < 3; ++i) slow.push_back(stalledGuest(port(1), h.s.sessionCode(), [&] { pump({&h.s}, 300ms); }));
    CHECK(pump({&h.s}, 3s, [&] { return h.s.guestCount() == 3; }));
    OldGuest evil({&h.s}, port(1), h.s.sessionCode(), "Evil");
    const std::string m = json{{"type", "share_chunk"}, {"id", "nope"}, {"index", 0}, {"data", std::string(200 * 1024, 'x')}}.dump();
    const double mb = privateMb();
    double most = 0;
    const double end = ms() + 20000;
    for (int i = 0; ms() < end && most < 700; ++i) {
        if (evil.ws->bufferedAmount() < 4 * 1024 * 1024) evil.ws->send(m);
        pump({&h.s}, 1ms);
        most = std::max(most, privateMb() - mb);
    }
    std::printf("      host +%.0f MB with three guests that do not read\n", most);
    CHECK(most < 150);
    for (SOCKET s : slow) closesocket(s);
}

// One guest that lost its line, and a picture for another one.
static void attack_one_silent() {
    { std::ofstream f("pic.bin", std::ios::binary); f << std::string(12 * 1024 * 1024, 'x'); }
    Person h("H"), g("G");
    const Sessions all{&h.s, &g.s};
    openRoom(h.s, port(1));
    enter(all, g.s, port(1), h.s.sessionCode());
    const SOCKET slow = stalledGuest(port(1), h.s.sessionCode(), [&] { pump(all, 500ms); });
    CHECK(pump(all, 3s, [&] { return h.s.guestCount() == 2; }));
    int64_t got = 0;
    g.s.setShareProgressCallback([&](const std::string&, const std::string&, const std::string&, const std::string&,
                                     int64_t, int64_t n, bool, bool, bool) { got = n; });
    CHECK(h.s.sendSharedFile("pic.bin"));
    pump(all, 25s, [&] { return got == 12 * 1024 * 1024; });
    std::printf("      after 25 s the good guest has %.1f of 12 MB\n", got / 1048576.0);
    CHECK(got == 12 * 1024 * 1024);
    closesocket(slow);
}

// Eight tiny files nobody answers.
static void attack_share_slots() {
    std::ofstream("hello.txt") << "hello";
    Person h("H"), a("A");
    const Sessions all{&h.s, &a.s};
    openRoom(h.s, port(1));
    enter(all, a.s, port(1), h.s.sessionCode());
    OldGuest evil(all, port(1), h.s.sessionCode(), "Evil");
    for (int i = 0; i < 8; ++i) {
        const std::string id = "e" + std::to_string(i);
        evil.send({{"type", "share_meta"}, {"id", id}, {"name", "x.txt"}, {"size", 3}, {"totalChunks", 1}, {"sender", "Evil"}});
        evil.send({{"type", "share_chunk"}, {"id", id}, {"index", 0}, {"data", "YWJj"}});
        evil.send({{"type", "share_done"}, {"id", id}, {"sha1", ""}});
    }
    pump(all, 1s);
    CHECK(h.s.pendingShareOffers().size() == 8);
    CHECK(a.s.sendSharedFile("hello.txt"));
    pump(all, 3s);
    bool seen = false;
    for (const auto& o : h.s.pendingShareOffers()) seen |= o.name == "hello.txt";
    std::printf("      the friend's file is offered to the host: %d\n", seen);
    CHECK(seen);
}

// A stranger answers on one of the addresses a guest tries: unencrypted, though encryption is required.
static void attack_plain_clock() {
    rtc::WebSocketServer::Configuration c;
    c.port = static_cast<uint16_t>(port(2));
    c.bindAddress = "127.0.0.1";
    rtc::WebSocketServer stranger(c);
    std::vector<std::shared_ptr<rtc::WebSocket>> held;
    stranger.onClient([&](std::shared_ptr<rtc::WebSocket> ws) {
        held.push_back(ws);
        auto* raw = ws.get();
        ws->onOpen([raw] {
            const double t = ms();
            const std::string pong = json{{"type", "pong"}, {"t", t}, {"st", t + 25000}}.dump(); // 25 s wrong
            rtc::binary b{std::byte{'F'}, std::byte{0x07}};
            for (char x : pong) b.push_back(static_cast<std::byte>(x));
            raw->send(b);
        });
    });
    Person<LivePlayer> h("H"), g("G");
    const Sessions all{&h.s, &g.s};
    openRoom(h.s, port(1));
    h.p.play();
    h.s.notifyLocalAction();
    NoisyRoad road(port(1), 20, 5);
    auto target = SyncSession::parseJoinText(h.s.displayCode());
    target.addresses = {url(port(2)), url(road.here)};
    target.internet = false;
    target.requireV2 = true;
    g.s.joinTarget(target);
    pump(all, 10s, [&] { return g.s.hostOnline(); });
    CHECK(g.s.hostOnline() && g.s.encrypted());
    pump(all, 6s);
    std::printf("      guest is at %.1f s, host at %.1f s\n", g.p.exact(), h.p.exact());
    CHECK(std::abs(g.p.exact() - h.p.exact()) < 1.0);
}



// Handshakes side by side: how many codes can be tried before the limit works?
static void attack_parallel_guess() {
    Person h("H");
    openRoom(h.s, port(1));
    std::atomic<int> wrong{0}, blocked{0};
    std::vector<std::shared_ptr<Link>> links;
    const int n = number("COUNT", 200);
    for (int i = 0; i < n; ++i) {
        const auto socket = std::make_shared<rtc::WebSocket>();
        const auto link = std::make_shared<Link>(socket);
        link->secureAsGuest("WRONG" + std::to_string(i), true);
        Link::Handlers handlers;
        handlers.closed = [&](std::string reason) {
            if (reason == "wrong_code") ++wrong; else if (reason == "too_many_attempts") ++blocked;
        };
        link->start(std::move(handlers));
        socket->open(url(port(1)));
        links.push_back(link);
    }
    pump({&h.s}, 10s, [&] { return wrong + blocked >= n; });
    std::printf("      %d codes at once from one address: %d were really tried, %d refused\n", n, wrong.load(), blocked.load());
    CHECK(wrong <= 20);
    for (const auto& l : links) l->close();
    pump({&h.s}, 500ms);
    std::_Exit(g_failed ? 1 : 0);
}

// An honest guest behind the address of somebody who guessed wrong, after a short drop.
static void attack_innocent_out() {
    Person h("H"), g("G");
    const Sessions all{&h.s, &g.s};
    openRoom(h.s, port(1));
    NoisyRoad road(port(1), 1, 1);
    enter(all, g.s, road.here, h.s.sessionCode());
    auto ws = rawPeer(all, port(1));
    for (int i = 0; i < 12; ++i) ws->send(joinMsg("guest", "BAD" + std::to_string(i), "x"));
    pump(all, 1s);
    road.cut();
    pump(all, 10s, [&] { return !g.s.sessionActive(); });
    std::printf("      the friend who was in the room: session %d, reason \"%s\"\n", g.s.sessionActive(), g.s.lastErrorReason().c_str());
    CHECK(g.s.sessionActive());
}
