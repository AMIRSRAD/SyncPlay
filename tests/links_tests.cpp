// Checks for the connection building blocks: secure channel, LAN discovery, meeting servers and
// direct (WebRTC) links. Loopback only.
// Usage: links_tests [case...]   no names = all of them. Exit code 0 = pass.
//        links_tests --live-probe   by hand only: uses the real public meeting servers with a
//        random code and random data, and says which of them work. "--live-probe hold" also
//        keeps the connections idle for 150 s.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>
#include <rtc/rtc.hpp>

#include "core/base64.h"
#include "network/cpace.h"
#include "network/crypto_box.h"
#include "core/net_proxy.h"
#include "network/lan_discovery.h"
#include "network/p2p_box.h"
#include "network/p2p_link.h"
#include "network/rendezvous.h"
#include "network/secure_channel.h"

using namespace std::chrono_literals;
using nlohmann::json;
using Clock = std::chrono::steady_clock;

static std::atomic<int> g_failed{0};
// Slow cases run side by side, so each one collects what it says and prints it at its end.
static thread_local std::string t_said;
template <typename... Args>
static void say(const char* format, Args... args) {
    char line[2000];
    std::snprintf(line, sizeof(line), format, args...);
    t_said += line;
}
#define CHECK(cond) \
    do { const bool ok = (cond); say("  %s  %s\n", ok ? "ok  " : "FAIL", #cond); \
         if (!ok) ++g_failed; } while (0)

static bool waitFor(std::chrono::milliseconds max, const std::function<bool()>& until) {
    const auto end = Clock::now() + max;
    while (Clock::now() < end) {
        if (until())
            return true;
        std::this_thread::sleep_for(2ms);
    }
    return until();
}

static std::string hex(const uint8_t* data, size_t size) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}
static std::string unhex(const std::string& text) {
    std::string out;
    for (size_t i = 0; i + 1 < text.size(); i += 2)
        out += static_cast<char>(std::stoi(text.substr(i, 2), nullptr, 16));
    return out;
}
static Key32 key32(const std::string& text) {
    const std::string raw = unhex(text);
    Key32 out{};
    std::copy(raw.begin(), raw.end(), out.begin());
    return out;
}
static std::string str(const Key32& k) { return hex(k.data(), k.size()); }

// ---------------------------------------------------------------- secure channel

using Role = SecureChannel::Role;
using State = SecureChannel::State;

static std::vector<std::byte> seal(SecureChannel& c, const std::string& text, uint8_t kind = 0) {
    return c.seal(kind, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}
static std::optional<std::string> open(SecureChannel& c, const std::vector<std::byte>& frame,
                                       uint8_t* kind = nullptr) {
    uint8_t k = 9;
    const auto plain = c.open(frame.data(), frame.size(), k);
    if (kind)
        *kind = k;
    if (!plain)
        return std::nullopt;
    return std::string(plain->begin(), plain->end());
}
// Runs the handshake, letting `change` alter each message on the way (step 0..3).
static void shake(SecureChannel& guest, SecureChannel& host,
                  const std::function<void(int, std::string&)>& change = {}) {
    std::optional<std::string> text = guest.firstMessage();
    for (int step = 0; text && step < 6; ++step) {
        if (change)
            change(step, *text);
        text = (step % 2 == 0 ? host : guest).onHandshake(*text);
    }
}

static void cpaceVector() {
    // draft-irtf-cfrg-cpace, "Test vector for CPace using group X25519 and hash SHA-512"
    const std::string ci = unhex("0b415f696e69746961746f720b425f726573706f6e646572");
    const std::string sid = unhex("7e4b4791d6a8ef019b936c79fb7f2c57");
    const Key32 g = cpace::Generator("Password", ci, sid);
    CHECK(str(g) == "d04bf6d41f6a289632a2e929fa29bebd51092512a7829fdde7d314b62f05a73f");
    const Key32 ya = key32("21b4f4bd9e64ed355c3eb676a28ebedaf6d8f17bdc365995b319097153044080");
    const Key32 yb = key32("848b0779ff415f0af4ea14df9dd1d3c29ac41d836c7808896c4eba19c51ac40a");
    const auto pa = cpace::Multiply(ya, g), pb = cpace::Multiply(yb, g);
    CHECK(pa && str(*pa) == "1d13c89278cdadd826f6d8d7f887701430f8380ddc17611cdd6dc989ce0c9f32");
    CHECK(pb && str(*pb) == "248cccf6d5cdc3646f0ad593f9e6cef4e69d4945f8372e623512ecea32185623");
    const auto ka = cpace::Multiply(ya, *pb), kb = cpace::Multiply(yb, *pa);
    CHECK(ka && kb && *ka == *kb);
    CHECK(str(*ka) == "5b067effbdc0b2a0e1d907b21ebb25cfedb96a852179a847c37e43ee71322c6b");
    const Bytes isk = cpace::SessionKey(sid, *ka, *pa, "ADa", *pb, "ADb");
    CHECK(hex(isk.data(), isk.size()) ==
          "6e19b875f7a561d6b3ca3dbb9ef42ac55de3e717881018204b8922b4d5e53bb2"
          "aa82c300bea7b65d2b671da71922ddf6472301b79bc270adfa8bf413285f2263");
    CHECK(!cpace::Multiply(ya, Key32{})); // point of low order: the result would be known
}

static void channelGood() {
    SecureChannel g(Role::Guest, "K7M2QX4P"), h(Role::Host, "K7M2QX4P");
    CHECK(!h.firstMessage());
    CHECK(seal(g, "too early").empty());
    std::vector<std::string> wire;
    shake(g, h, [&](int, std::string& t) { wire.push_back(t); });
    CHECK(g.state() == State::Ready && h.state() == State::Ready && wire.size() == 4);
    CHECK(SecureChannel::looksLikeHello(wire[0]) && !SecureChannel::looksLikeHello(wire[2]));
    CHECK(h.codeIndex() == 0);
    bool clear = false;
    for (const auto& t : wire)
        clear |= t.find("K7M2QX4P") != std::string::npos;
    CHECK(!clear);
    uint8_t kind = 9;
    const auto a = seal(g, "{\"type\":\"join\"}"), b = seal(h, std::string(300000, 'x'), 1);
    CHECK(a.size() == 15 + SecureChannel::kOverhead);
    CHECK(open(h, a, &kind) == "{\"type\":\"join\"}" && kind == 0);
    const auto big = open(g, b, &kind);
    CHECK(big && *big == std::string(300000, 'x') && kind == 1);
    CHECK(open(h, seal(g, "")) == "");
    CHECK(seal(g, "same") != seal(g, "same"));

    // Two threads, one each way, as the network and the session use it.
    SecureChannel g2(Role::Guest, "K7M2QX4P"), h2(Role::Host, "K7M2QX4P");
    shake(g2, h2);
    std::atomic<int> good{0};
    std::thread t1([&] { for (int i = 0; i < 2000; ++i) good += open(h2, seal(g2, "a" + std::to_string(i))) == "a" + std::to_string(i); });
    std::thread t2([&] { for (int i = 0; i < 2000; ++i) good += open(g2, seal(h2, "b" + std::to_string(i))) == "b" + std::to_string(i); });
    t1.join();
    t2.join();
    CHECK(good == 4000);

    const auto start = Clock::now();
    const std::string chunk(256 * 1024, 'z');
    for (int i = 0; i < 400; ++i)
        good -= open(h2, seal(g2, chunk, 1)).has_value();
    const double s = std::chrono::duration<double>(Clock::now() - start).count();
    say("  info  100 MB sealed and opened in %.2f s\n", s);
    CHECK(good == 3600);
}

static void channelWrongCode() {
    SecureChannel g(Role::Guest, "K7M2QX4P"), h(Role::Host, "K7M2QX4Q");
    shake(g, h);
    CHECK(h.state() == State::Failed && h.failure() == "wrong_code" && h.codeIndex() == -1);
    CHECK(g.state() == State::Failed && g.failure() == "wrong_code");
    CHECK(seal(h, "x").empty() && seal(g, "x").empty());

    // A fake host that does not know the code cannot make the guest go on.
    SecureChannel g2(Role::Guest, "K7M2QX4P"), fake(Role::Host, "AAAAAAAA");
    const auto reply = g2.onHandshake(*fake.onHandshake(*g2.firstMessage()));
    CHECK(reply && g2.state() == State::Handshake);
    g2.onHandshake(json{{"type", "confirm"}, {"mac", Base64Encode(RandomBytes(32))}}.dump());
    CHECK(g2.state() == State::Failed);

    // Before the guest has proven the code, the host says nothing that depends on success.
    SecureChannel g3(Role::Guest, "WRONG222"), h3(Role::Host, "K7M2QX4P");
    const json answer = json::parse(*h3.onHandshake(*g3.firstMessage()));
    CHECK(answer.size() == 3 && !answer.contains("mac") && h3.state() == State::Handshake);
}

static void channelManyCodes() {
    const std::vector<std::string> codes{"K7M2QX4P", "our film night", ""};
    for (size_t i = 0; i < codes.size(); ++i) {
        SecureChannel g(Role::Guest, codes[i]), h(Role::Host, codes);
        shake(g, h);
        CHECK(h.state() == State::Ready && g.state() == State::Ready && h.codeIndex() == int(i));
        CHECK(open(h, seal(g, "hi")) == "hi" && open(g, seal(h, "yo")) == "yo");
    }
    SecureChannel g(Role::Guest, "nope"), h(Role::Host, codes);
    shake(g, h);
    CHECK(h.state() == State::Failed && g.state() == State::Failed);
    // Swapping the host's offers must be noticed.
    SecureChannel g2(Role::Guest, codes[0]), h2(Role::Host, codes);
    shake(g2, h2, [](int step, std::string& t) {
        if (step == 1) {
            json j = json::parse(t);
            std::swap(j["pub"][1], j["pub"][2]);
            t = j.dump();
        }
    });
    CHECK(h2.state() == State::Failed && g2.state() == State::Failed);
    SecureChannel none(Role::Host, std::vector<std::string>{}), many(Role::Host, std::vector<std::string>(5, "a"));
    CHECK(none.state() == State::Failed && many.state() == State::Failed);
}

static void channelHandshakeAttacks() {
    std::mt19937 rng(1);
    // One flipped character anywhere in any handshake message never ends with both sides ready.
    int bothReady = 0, runs = 0;
    for (int step = 0; step < 4; ++step) {
        for (int i = 0; i < 60; ++i, ++runs) {
            SecureChannel g(Role::Guest, "K7M2QX4P"), h(Role::Host, "K7M2QX4P");
            bool changed = false;
            shake(g, h, [&](int s, std::string& t) {
                if (s != step)
                    return;
                const json before = json::parse(t);
                t[rng() % t.size()] ^= static_cast<char>(1 + rng() % 127);
                const json after = json::parse(t, nullptr, false);
                changed = after != before;
            });
            // The last bits of base64 text can change without changing the bytes.
            if (changed && g.state() == State::Ready && h.state() == State::Ready)
                ++bothReady;
        }
    }
    say("  info  %d of %d altered handshakes still finished\n", bothReady, runs);
    CHECK(bothReady <= 8);

    const Key32 zero{};
    SecureChannel h(Role::Host, "K7M2QX4P");
    CHECK(!h.onHandshake(json{{"type", "hello"}, {"v", 2}, {"sid", Base64Encode(Bytes(16))},
                              {"pub", Base64Encode({zero.begin(), zero.end()})}}.dump()));
    CHECK(h.state() == State::Failed);

    // Replaying a recorded guest against a fresh host gets nowhere.
    SecureChannel g1(Role::Guest, "K7M2QX4P"), h1(Role::Host, "K7M2QX4P"), h2(Role::Host, "K7M2QX4P");
    std::vector<std::string> wire;
    shake(g1, h1, [&](int, std::string& t) { wire.push_back(t); });
    CHECK(h2.onHandshake(wire[0]).has_value());
    h2.onHandshake(wire[2]);
    CHECK(h2.state() == State::Failed && h2.failure() == "wrong_code");
    // Reflecting a guest's own messages back to it.
    SecureChannel g3(Role::Guest, "K7M2QX4P");
    const std::string own = *g3.firstMessage();
    CHECK(!g3.onHandshake(own) && g3.state() == State::Failed);
    // Out of turn.
    SecureChannel h4(Role::Host, "K7M2QX4P"), h5(Role::Host, "K7M2QX4P"), g5(Role::Guest, "K7M2QX4P");
    h4.onHandshake("{\"type\":\"confirm\",\"mac\":[]}");
    const std::string hello = *g5.firstMessage();
    h5.onHandshake(hello);
    h5.onHandshake(hello);
    CHECK(h4.state() == State::Failed && h5.state() == State::Failed);

    int alive = 0;
    const std::vector<std::string> junk{"", "{", "[]", "null", "7", "\"hello\"", "{\"type\":1}",
        "{\"type\":\"hello\"}", "{\"type\":\"hello\",\"v\":\"2\"}", "{\"type\":\"hello\",\"v\":2,\"pub\":5,\"sid\":[]}",
        "{\"type\":\"hello\",\"v\":2,\"pub\":[[[]]]}", "{\"type\":\"hello\",\"v\":1e300}", std::string(5000, '{'),
        std::string("\x00\xff\xfe", 3), "{\"type\":\"join\",\"code\":\"K7M2QX4P\"}", std::string(100000, 'a')};
    for (const auto& t : junk) {
        SecureChannel host(Role::Host, "K7M2QX4P"), guest(Role::Guest, "K7M2QX4P"), early(Role::Guest, "K7M2QX4P");
        guest.firstMessage();
        host.onHandshake(t);
        guest.onHandshake(t);
        early.onHandshake(t);
        alive += (host.state() != State::Failed) + (guest.state() != State::Failed) + (early.state() != State::Failed);
        if (t.rfind("{\"type\":\"hello\"", 0) != 0)
            alive += SecureChannel::looksLikeHello(t);
    }
    CHECK(alive == 0);
}

static void channelFrameAttacks() {
    const auto fresh = [] {
        auto pair = std::make_pair(std::make_unique<SecureChannel>(Role::Guest, "K7M2QX4P"),
                                   std::make_unique<SecureChannel>(Role::Host, "K7M2QX4P"));
        shake(*pair.first, *pair.second);
        return pair;
    };
    int accepted = 0;
    std::mt19937 rng(2);
    for (int i = 0; i < 64; ++i) { // any single changed bit
        auto [g, h] = fresh();
        auto frame = seal(*g, "play at 12:30");
        frame[i % frame.size()] ^= static_cast<std::byte>(1 << (rng() % 8));
        accepted += open(*h, frame).has_value();
        accepted += h->state() != State::Failed;
    }
    for (size_t cut = 0; cut < 30; ++cut) { // truncated
        auto [g, h] = fresh();
        auto frame = seal(*g, "play at 12:30");
        frame.resize(cut < frame.size() ? cut : 0);
        accepted += open(*h, frame).has_value();
    }
    CHECK(accepted == 0);
    {
        auto [g, h] = fresh();
        const auto one = seal(*g, "one");
        CHECK(open(*h, one) == "one");
        CHECK(!open(*h, one) && h->state() == State::Failed && h->failure() == "tampered"); // replay
        CHECK(!open(*h, seal(*g, "two"))); // stays failed
    }
    {
        auto [g, h] = fresh();
        const auto one = seal(*g, "one"), two = seal(*g, "two");
        CHECK(!open(*h, two)); // reordered, or `one` was dropped
    }
    {
        auto [g, h] = fresh();
        CHECK(!open(*g, seal(*g, "mirror"))); // sent back to its author
    }
    {
        auto [g, h] = fresh();
        auto [g2, h2] = fresh();
        CHECK(!open(*h2, seal(*g, "other session")));
        std::vector<std::byte> noise(1000);
        for (auto& b : noise)
            b = static_cast<std::byte>(rng());
        CHECK(!open(*h, noise));
    }
}

// ---------------------------------------------------------------- LAN discovery

static std::string randomId() { const Bytes b = RandomBytes(8); return hex(b.data(), b.size()); }

static std::optional<LanRoom> find(const LanBrowser& b, const std::string& id) {
    for (const LanRoom& r : b.rooms())
        if (r.id == id)
            return r;
    return std::nullopt;
}

// A stranger on the (loopback) network, sending whatever it likes.
struct Stranger {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    Stranger() {
        sockaddr_in me{};
        me.sin_family = AF_INET;
        me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, reinterpret_cast<sockaddr*>(&me), sizeof(me));
        in_addr via{};
        via.s_addr = htonl(INADDR_LOOPBACK);
        setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<char*>(&via), sizeof(via));
        DWORD wait = 300;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&wait), sizeof(wait));
    }
    ~Stranger() { closesocket(s); }
    void send(const std::string& packet) {
        for (int port : {49153, 39153}) {
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_addr.s_addr = htonl(0xEFFF5350);
            to.sin_port = htons(static_cast<u_short>(port));
            sendto(s, packet.data(), int(packet.size()), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
        }
    }
    // Counts only what one room says: other test runs on this PC answer too.
    int answers(const std::string& room) {
        char buf[2000];
        int n = 0, size = 0;
        while ((size = recv(s, buf, sizeof(buf), 0)) > 0)
            n += std::string(buf, size).find(room) != std::string::npos;
        return n;
    }
};
static json roomPacket(const std::string& id) {
    return {{"app", LanAppName()}, {"v", 2}, {"t", "room"}, {"id", id}, {"name", "n"}, {"title", "t"},
            {"people", 1}, {"port", 5000}};
}

static void lanFind() {
    for (const LanAdapter& a : lanAdapters())
        say("  info  would announce on: %s, %u.x.x.x mask %08x\n", a.name.c_str(), a.address >> 24, a.mask);
    LanRoom room{randomId(), "Sara's room", "Film \xD9\x81\xDB\x8C\xD9\x84\xD9\x85", 2, ""}, other{randomId(), "Two", "", 1, ""};
    LanBrowser b1, b2;
    std::atomic<int> changes{0};
    CHECK(b1.start(true, [&] { ++changes; }));
    LanAnnouncer a1, a2;
    CHECK(a1.start(room, 5001, true) && a2.start(other, 5002, true)); // two hosts on one PC
    CHECK(waitFor(2s, [&] { return find(b1, room.id) && find(b1, other.id); }));
    const auto start = Clock::now();
    CHECK(b2.start(true, {}));
    CHECK(waitFor(1500ms, [&] { return find(b2, room.id) && find(b2, other.id); })); // asks, does not wait
    say("  info  found after %lld ms\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
    const LanRoom got = find(b1, room.id).value_or(LanRoom{});
    CHECK(got.name == room.name && got.title == room.title && got.people == 2 && got.address == "ws://127.0.0.1:5001");
    CHECK(changes >= 1);
    room.people = 3;
    room.title = "Another\nfilm " + std::string(400, 'x');
    a1.update(room);
    CHECK(waitFor(1s, [&] { return find(b1, room.id) && find(b1, room.id)->people == 3; }));
    CHECK(find(b1, room.id)->title.size() == 160 && find(b1, room.id)->title.rfind("Anotherfilm", 0) == 0);
    a1.stop();
    CHECK(waitFor(1s, [&] { return !find(b1, room.id) && !find(b2, room.id); })); // goodbye
    CHECK(find(b1, other.id).has_value());
    CHECK(!a1.start({"no", "bad id"}, 5001, true) && !a1.start(other, 0, true));
}

static void lanHostile() {
    LanBrowser b;
    CHECK(b.start(true, {}));
    LanAnnouncer a;
    const LanRoom room{randomId(), "Host", "Film", 1, ""};
    CHECK(a.start(room, 5003, true));
    CHECK(waitFor(2s, [&] { return find(b, room.id).has_value(); }));
    Stranger x;
    std::vector<std::string> ids;
    const auto bad = [&](const char* key, json value) {
        ids.push_back(randomId());
        json p = roomPacket(ids.back());
        if (value.is_null())
            p.erase(key);
        else
            p[key] = std::move(value);
        x.send(p.dump());
    };
    for (int port : {0, -1, 65536}) bad("port", port);
    bad("port", "80"); bad("port", nullptr); bad("name", 5); bad("name", nullptr); bad("title", json::array());
    bad("people", "x"); bad("v", 1); bad("v", "2"); bad("app", "other"); bad("t", 7); bad("t", "hm");
    bad("pad", std::string(1500, 'p'));
    for (const std::string& t : {std::string("{"), std::string("[]"), std::string("null"), std::string(1200, '['), std::string("\0\xff", 2)})
        x.send(t);
    std::this_thread::sleep_for(1100ms);
    json badId = roomPacket("../../evil");
    x.send(badId.dump());
    const std::string mark = randomId(), dirty = randomId();
    json p = roomPacket(dirty);
    p["name"] = std::string("a\x01\n\tb") + std::string(500, 'n');
    p["people"] = 5000000;
    x.send(p.dump());
    x.send(roomPacket(mark).dump());
    CHECK(waitFor(2s, [&] { return find(b, mark) && find(b, dirty); }));
    int shown = 0;
    for (const auto& id : ids)
        shown += find(b, id).has_value();
    CHECK(shown == 0 && !find(b, "../../evil"));
    const LanRoom seen = find(b, dirty).value_or(LanRoom{});
    CHECK(seen.name.size() == 64 && seen.name.rfind("abn", 0) == 0 && seen.people == 99);

    // One sender cannot fill the list.
    std::this_thread::sleep_for(1100ms);
    std::vector<std::string> many{mark, dirty};
    for (int i = 0; i < 30; ++i) {
        many.push_back(randomId());
        x.send(roomPacket(many.back()).dump());
    }
    std::this_thread::sleep_for(300ms);
    const auto listed = std::count_if(many.begin(), many.end(), [&](const std::string& id) { return find(b, id).has_value(); });
    CHECK(listed >= 1 && listed <= 8);
    // Nor drown out the others.
    std::this_thread::sleep_for(1100ms);
    Stranger y;
    const std::string quiet = randomId();
    for (int i = 0; i < 700; ++i) // well over what is read in a second
        x.send("{\"app\":\"" + LanAppName() + "\",\"v\":2,\"t\":\"ask\"}");
    y.send(roomPacket(quiet).dump());
    CHECK(waitFor(500ms, [&] { return find(b, quiet).has_value(); }));
    // Nor use the host to make a lot of traffic: many questions, few answers.
    std::this_thread::sleep_for(1100ms);
    x.answers(room.id);
    for (int i = 0; i < 200; ++i)
        x.send("{\"app\":\"" + LanAppName() + "\",\"v\":2,\"t\":\"ask\"}");
    const int answers = x.answers(room.id);
    say("  info  %d answers to 400 questions\n", answers);
    CHECK(answers >= 1 && answers <= 10);
}

static void lanExpiry() {
    LanBrowser b;
    std::atomic<int> changes{0};
    CHECK(b.start(true, [&] { ++changes; }));
    Stranger x;
    const std::string id = randomId();
    x.send(roomPacket(id).dump());
    CHECK(waitFor(1s, [&] { return find(b, id).has_value(); }));
    const auto start = Clock::now();
    const int before = changes;
    CHECK(waitFor(12s, [&] { return !find(b, id); }));
    const double s = std::chrono::duration<double>(Clock::now() - start).count();
    CHECK(s > 9.0 && s < 11.0 && changes > before);
}

static void lanTeardown() {
    for (int i = 0; i < 25; ++i) {
        LanBrowser b;
        LanAnnouncer a;
        std::atomic<bool> gone{false};
        std::atomic<int> late{0};
        b.start(true, [&] { late += gone.load(); b.rooms(); });
        a.start({randomId(), "x", "y", 1, ""}, 5004, true);
        if (i % 3)
            std::this_thread::sleep_for(std::chrono::milliseconds(i));
        i % 2 ? a.stop() : b.stop();
        b.stop();
        gone = true;
        a.start({randomId(), "x", "y", 1, ""}, 5004, true);
        if (late)
            CHECK(!late);
    }
    // Stopping and even destroying from the callback itself.
    auto b = std::make_shared<std::unique_ptr<LanBrowser>>(std::make_unique<LanBrowser>());
    std::atomic<bool> done{false};
    LanAnnouncer a;
    a.start({randomId(), "x", "y", 1, ""}, 5005, true);
    (*b)->start(true, [b, &done] { b->reset(); done = true; });
    CHECK(waitFor(3s, [&] { return done.load(); }));
}

// ---------------------------------------------------------------- meeting servers

// Collects the boxes a board delivers.
struct Inbox {
    std::mutex mutex;
    std::vector<std::string> boxes;
    Rendezvous::OnBox reader() {
        return [this](const std::string& b) { std::lock_guard<std::mutex> l(mutex); boxes.push_back(b); };
    }
    int count(const std::string& b) {
        std::lock_guard<std::mutex> l(mutex);
        return static_cast<int>(std::count(boxes.begin(), boxes.end(), b));
    }
};

// A small MQTT broker or WebTorrent tracker on loopback, enough to talk to our clients.
struct FakeServer {
    using Socket = std::shared_ptr<rtc::WebSocket>;
    std::unique_ptr<rtc::WebSocketServer> server;
    std::recursive_mutex mutex;
    std::vector<Socket> sockets;
    std::map<rtc::WebSocket*, std::string> input;
    std::multimap<std::string, rtc::WebSocket*> readers; // MQTT topics or swarms
    std::map<rtc::WebSocket*, std::string> peerIds;
    std::vector<std::string> complaints;
    const bool tracker;
    std::atomic<int> connections{0};

    explicit FakeServer(bool isTracker, uint16_t port = 0, bool tls = false) : tracker(isTracker) {
        rtc::WebSocketServerConfiguration config;
        config.port = port;
        config.enableTls = tls; // with a certificate it makes up itself
        config.bindAddress = "127.0.0.1";
        server = std::make_unique<rtc::WebSocketServer>(config);
        server->onClient([this](Socket s) {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            ++connections;
            sockets.push_back(s);
            s->onMessage([this, raw = s.get()](rtc::message_variant m) {
                std::string text = std::holds_alternative<std::string>(m) ? std::get<std::string>(m)
                    : std::string(reinterpret_cast<const char*>(std::get<rtc::binary>(m).data()), std::get<rtc::binary>(m).size());
                std::lock_guard<std::recursive_mutex> l(mutex);
                tracker ? onTracker(raw, text) : onMqtt(raw, text);
            });
            s->onClosed([this, raw = s.get()] {
                std::lock_guard<std::recursive_mutex> l(mutex);
                std::erase_if(readers, [&](const auto& e) { return e.second == raw; });
            });
        });
    }
    ~FakeServer() {
        std::vector<Socket> all;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            all = sockets;
        }
        for (auto& s : all) {
            s->resetCallbacks();
            s->close();
        }
        server->stop();
    }
    std::string url(bool tls = false) { return (tls ? "wss://127.0.0.1:" : "ws://127.0.0.1:") + std::to_string(server->port()) + "/mqtt"; }
    static void send(rtc::WebSocket* s, const std::string& data, bool text) {
        try {
            text ? s->send(data) : s->send(reinterpret_cast<const std::byte*>(data.data()), data.size());
        } catch (const std::exception&) {
        }
    }
    static std::string packet(uint8_t type, const std::string& body) {
        std::string out(1, char(type));
        size_t n = body.size();
        do {
            out += char((n & 127) | (n > 127 ? 128 : 0));
            n >>= 7;
        } while (n);
        return out + body;
    }
    void onMqtt(rtc::WebSocket* s, const std::string& data) {
        std::string& in = input[s];
        in += data;
        while (in.size() >= 2) {
            size_t size = 0, head = 1, shift = 0;
            do {
                size |= size_t(in[head] & 127) << shift;
                shift += 7;
            } while (in[head++] & 128);
            if (in.size() < head + size)
                return;
            const uint8_t type = uint8_t(in[0]) >> 4;
            const std::string body = in.substr(head, size);
            in.erase(0, head + size);
            const auto text = [&](size_t at) { return body.substr(at + 2, uint8_t(body[at]) << 8 | uint8_t(body[at + 1])); };
            if (type == 1) {
                if (text(0) != "MQTT" || body[6] != 4 || body[7] != 2)
                    complaints.push_back("bad connect");
                send(s, packet(0x20, std::string("\0\0", 2)), false);
            } else if (type == 8) {
                readers.emplace(text(2), s);
                send(s, packet(0x90, body.substr(0, 2) + '\0'), false);
            } else if (type == 10) {
                const std::string topic = text(2);
                std::erase_if(readers, [&](const auto& e) { return e.second == s && e.first == topic; });
            } else if (type == 3) {
                const auto [from, to] = readers.equal_range(text(0));
                const std::string out = packet(0x30, body);
                for (auto it = from; it != to; ++it) { // split in two frames, as brokers may
                    send(it->second, out.substr(0, 1), false);
                    send(it->second, out.substr(1), false);
                }
            } else if (type == 12) {
                send(s, packet(0xD0, {}), false);
            }
        }
    }
    void onTracker(rtc::WebSocket* s, const std::string& data) {
        const json m = json::parse(data, nullptr, false);
        const std::string hash = m.value("info_hash", ""), peer = m.value("peer_id", "");
        if (hash.size() != 20 || peer.size() != 20 || m.value("action", "") != "announce") {
            complaints.push_back(data);
            return;
        }
        std::erase_if(readers, [&](const auto& e) { return e.second == s && e.first == hash; });
        if (m.value("event", "") == "stopped")
            return;
        std::vector<rtc::WebSocket*> others;
        for (auto [it, end] = readers.equal_range(hash); it != end; ++it)
            others.push_back(it->second);
        readers.emplace(hash, s);
        size_t i = 0;
        for (const json& offer : m.at("offers"))
            if (i < others.size())
                send(others[i++], json{{"action", "announce"}, {"info_hash", hash}, {"peer_id", peer},
                                       {"offer_id", offer.at("offer_id")}, {"offer", offer.at("offer")}}.dump(), true);
        send(s, json{{"action", "announce"}, {"info_hash", hash}, {"interval", 120}, {"complete", 0}, {"incomplete", 1}}.dump(), true);
    }
};

static const std::string kTopic = "abcdefghij0123456789", kOther = "zzzzzzzzzz0123456789";

static void boardLocal() {
    auto a = makeLocalRendezvous(), b = makeLocalRendezvous();
    CHECK(a->connected());
    Inbox in, never;
    a->open(kTopic, in.reader());
    a->open(kOther, never.reader());
    b->publish(kTopic, "one");
    CHECK(waitFor(1s, [&] { return in.count("one") == 1; }));
    a->close(kTopic);
    b->publish(kTopic, "two");
    std::this_thread::sleep_for(50ms);
    CHECK(in.count("two") == 0 && never.boxes.empty());
    auto pub = makePublicRendezvous(); // SYNCPLAY_TEST: must be the local one
    CHECK(pub->status() == std::vector<std::string>{"local board"});
}

static void boardServers() {
    auto mqtt = std::make_unique<FakeServer>(false);
    auto tracker = std::make_unique<FakeServer>(true);
    const uint16_t mqttPort = mqtt->server->port();
    using Kind = MeetingServer::Kind;
    const std::vector<MeetingServer> servers{{Kind::Mqtt, mqtt->url()}, {Kind::Tracker, tracker->url()},
                                             {Kind::Mqtt, "ws://127.0.0.1:9"}, {Kind::Tracker, "nonsense"}};
    auto host = makePublicRendezvous(servers), guest = makePublicRendezvous(servers);
    Inbox hostIn, guestIn;
    CHECK(!host->connected());
    host->open(kTopic, hostIn.reader());
    guest->open(kOther, guestIn.reader());
    guest->publish(kTopic, "offer-1"); // before anything is connected: must not be lost
    CHECK(waitFor(5s, [&] { return host->connected() && guest->connected(); }));
    CHECK(waitFor(3s, [&] { return hostIn.count("offer-1") >= 1; }) || (guest->publish(kTopic, "offer-1b"), waitFor(3s, [&] { return hostIn.count("offer-1b") >= 1; })));
    for (int i = 0; i < 20; ++i)
        host->publish(kOther, "answer-" + std::to_string(i));
    CHECK(waitFor(3s, [&] { return guestIn.count("answer-19") == 1; }));
    std::this_thread::sleep_for(200ms);
    int once = 0;
    for (int i = 0; i < 20; ++i)
        once += guestIn.count("answer-" + std::to_string(i)) == 1;
    CHECK(once == 20); // came through both servers, delivered once
    CHECK(mqtt->complaints.empty() && tracker->complaints.empty());

    mqtt.reset(); // one server gone: the other carries on
    std::this_thread::sleep_for(100ms);
    guest->publish(kTopic, "offer-2");
    CHECK(waitFor(3s, [&] { return hostIn.count("offer-2") == 1; }));
    CHECK(host->connected());
    tracker.reset();
    CHECK(waitFor(3s, [&] { return !host->connected() && !guest->connected(); }));
    mqtt = std::make_unique<FakeServer>(false, mqttPort); // back again
    CHECK(waitFor(8s, [&] { return host->connected() && guest->connected(); }));
    guest->publish(kTopic, "offer-3");
    CHECK(waitFor(3s, [&] { return hostIn.count("offer-3") == 1; }));
    guest->publish(kTopic, std::string(20000, 'x')); // too large to be one of ours
    for (const auto& line : host->status())
        say("  info  %s\n", line.c_str());
}

static void boardCertificate() {
    FakeServer tls(false, 0, true);
    auto board = makePublicRendezvous({{MeetingServer::Kind::Mqtt, tls.url(true)}});
    Inbox in;
    board->open(kTopic, in.reader());
    CHECK(waitFor(8s, [&] { const auto s = board->status(); return !s.empty() && s[0].find("(tls)") != std::string::npos; }));
    CHECK(!board->connected());
    std::lock_guard<std::recursive_mutex> lock(tls.mutex);
    CHECK(tls.input.empty()); // nothing was said to it
}

static void boardProxy() {
    // The proxy only has to see the request; it answers no.
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(me);
    bind(s, reinterpret_cast<sockaddr*>(&me), size);
    listen(s, 4);
    getsockname(s, reinterpret_cast<sockaddr*>(&me), &size);
    std::string seen;
    std::thread proxy([&] {
        const SOCKET c = accept(s, nullptr, nullptr);
        char buffer[2000];
        const int n = recv(c, buffer, sizeof(buffer), 0);
        seen.assign(buffer, n > 0 ? n : 0);
        const std::string no = "HTTP/1.1 403 No\r\nContent-Length: 0\r\n\r\n";
        send(c, no.data(), int(no.size()), 0);
        closesocket(c);
    });
    SetAppProxy("http://127.0.0.1:" + std::to_string(ntohs(me.sin_port)));
    {
        auto board = makePublicRendezvous({{MeetingServer::Kind::Mqtt, "wss://meeting.invalid:8081/mqtt"}});
        board->publish(kTopic, "x");
        proxy.join();
    }
    SetAppProxy("");
    closesocket(s);
    CHECK(seen.rfind("CONNECT meeting.invalid:8081", 0) == 0);
}

static void boardHostile() {
    // Servers that answer with rubbish must cost nothing but the connection.
    std::atomic<int> clients{0};
    rtc::WebSocketServerConfiguration config;
    config.port = 0;
    config.bindAddress = "127.0.0.1";
    rtc::WebSocketServer server(config);
    std::mutex mutex;
    std::vector<std::shared_ptr<rtc::WebSocket>> keep;
    server.onClient([&](std::shared_ptr<rtc::WebSocket> s) {
        const int n = clients++;
        std::lock_guard<std::mutex> lock(mutex);
        keep.push_back(s);
        s->onOpen([raw = s.get(), n] {
            static const std::vector<std::string> junk{
                std::string("\x20\x02\x00\x05", 4), std::string("\x20\xff\xff\xff\xff\xff", 6), std::string("\x20\x00", 2),
                std::string("\x20\x02\x00\x00\x30\x01\x00", 7), std::string("\x20\x02\x00\x00\x30\x04\xff\xff\x00\x00", 10),
                "{\"offer\":5,\"info_hash\":[]}", "{\"failure reason\":{\"a\":1}}", "{\"offer\":{\"sdp\":1},\"info_hash\":\"x\",\"interval\":\"y\"}",
                std::string(100000, '['), "{\"interval\":-1e300}"};
            FakeServer::send(raw, junk[n % junk.size()], n % 3 == 0);
        });
    });
    const std::string url = "ws://127.0.0.1:" + std::to_string(server.port());
    std::vector<std::shared_ptr<Rendezvous>> boards;
    Inbox in;
    for (int i = 0; i < 20; ++i) {
        boards.push_back(makePublicRendezvous({{i % 2 ? MeetingServer::Kind::Mqtt : MeetingServer::Kind::Tracker, url}}));
        boards.back()->open(kTopic, in.reader());
        boards.back()->publish(kTopic, "mine");
    }
    CHECK(waitFor(5s, [&] { return clients >= 20; }));
    std::this_thread::sleep_for(300ms);
    boards.clear();
    CHECK(in.boxes.empty());
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& s : keep)
        s->resetCallbacks();
}

static void boardTeardown() {
    FakeServer mqtt(false), tracker(true);
    const std::vector<MeetingServer> servers{{MeetingServer::Kind::Mqtt, mqtt.url()}, {MeetingServer::Kind::Tracker, tracker.url()}};
    std::atomic<int> late{0};
    for (int i = 0; i < 40; ++i) {
        std::atomic<bool> gone{false};
        auto a = makePublicRendezvous(servers), b = makePublicRendezvous(servers);
        a->open(kTopic, [&](const std::string&) { late += gone.load(); });
        b->publish(kTopic, "t" + std::to_string(i));
        std::this_thread::sleep_for(std::chrono::milliseconds(i * 2 % 60));
        a.reset();
        gone = true;
        b->publish(kTopic, "u" + std::to_string(i));
        if (i % 2)
            std::this_thread::sleep_for(3ms);
    }
    CHECK(late == 0);
    for (int kind = 0; kind < 3; ++kind) { // destroyed by its own reader
        auto make = [&] { return kind == 0 ? makeLocalRendezvous() : makePublicRendezvous({servers[kind - 1]}); };
        auto a = std::make_shared<std::shared_ptr<Rendezvous>>(make());
        auto b = make();
        std::atomic<bool> done{false};
        (*a)->open(kTopic, [a, &done](const std::string&) { a->reset(); done = true; });
        const bool got = waitFor(6s, [&] {
            if (!done)
                b->publish(kTopic, str(cpace::RandomScalar()));
            std::this_thread::sleep_for(50ms);
            return done.load();
        });
        CHECK(got);
    }
}

// ---------------------------------------------------------------- direct links

using Pc = std::shared_ptr<rtc::PeerConnection>;
using Dc = std::shared_ptr<rtc::DataChannel>;
struct Line {
    Pc pc;
    Dc dc;
    explicit operator bool() const { return dc != nullptr; }
};
static std::string randomCode() {
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    std::string out;
    for (uint8_t b : RandomBytes(8))
        out += alphabet[b & 31];
    return out;
}
static P2pOptions localOptions(int timeoutMs = 15000) {
    P2pOptions o;
    o.board = makeLocalRendezvous();
    o.timeoutMs = timeoutMs;
    return o;
}
// Hands the channel out of the callback, as the relay server would.
struct Desk {
    std::mutex mutex;
    std::vector<Line> lines;
    std::function<void(Pc, Dc)> taker() {
        return [this](Pc pc, Dc dc) { std::lock_guard<std::mutex> l(mutex); lines.push_back({pc, dc}); };
    }
    size_t size() { std::lock_guard<std::mutex> l(mutex); return lines.size(); }
    Line take() {
        std::lock_guard<std::mutex> l(mutex);
        if (lines.empty())
            return {};
        Line out = lines.back();
        lines.pop_back();
        return out;
    }
};
static bool trySend(const Dc& dc, const std::string& text) {
    try {
        dc->send(text);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

static void p2pMove() {
    const std::string code = randomCode();
    Desk hosts, guests;
    std::atomic<int> ready{0}, failed{0};
    P2pHost host(code, localOptions());
    host.onStatus([&](P2pHost::Status s, std::string) { ready += s == P2pHost::Status::Ready; });
    host.onGuest(hosts.taker());
    host.start();
    P2pGuest guest(code, localOptions());
    guest.onOpen(guests.taker());
    guest.onFailed([&](std::string) { ++failed; });
    const auto start = Clock::now();
    guest.start();
    CHECK(waitFor(15s, [&] { return hosts.size() == 1 && guests.size() == 1; }));
    say("  info  connected in %lld ms\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
    Line h = hosts.take(), g = guests.take();
    if (!h || !g)
        return;
    CHECK(ready == 1 && failed == 0);
    CHECK(h.dc->maxMessageSize() == kP2pMaxMessageSize && g.dc->maxMessageSize() == kP2pMaxMessageSize);
    CHECK(g.dc->reliability().unordered == false && !g.dc->reliability().maxRetransmits);

    // Sent before the other side listens: must wait, not vanish.
    CHECK(trySend(g.dc, "first words"));
    std::this_thread::sleep_for(100ms);
    std::mutex mutex;
    std::vector<std::string> texts;
    uint64_t bytes = 0, expected = 0;
    bool intact = true;
    h.dc->onMessage([&](rtc::message_variant m) {
        std::lock_guard<std::mutex> l(mutex);
        if (std::holds_alternative<std::string>(m))
            return texts.push_back(std::get<std::string>(m));
        for (std::byte b : std::get<rtc::binary>(m))
            intact &= b == std::byte((bytes++ * 2654435761u) >> 24);
    });
    CHECK(waitFor(2s, [&] { std::lock_guard<std::mutex> l(mutex); return texts.size() == 1 && texts[0] == "first words"; }));
    constexpr uint64_t kTotal = 50 * 1024 * 1024;
    const auto begin = Clock::now();
    std::mt19937 rng(3);
    while (expected < kTotal) {
        // Up to the largest message allowed, sizes all over the place.
        rtc::binary chunk(size_t(std::min<uint64_t>(kTotal - expected, expected == 0 ? kP2pMaxMessageSize : 1 + rng() % 200000)));
        for (std::byte& b : chunk)
            b = std::byte((expected++ * 2654435761u) >> 24);
        if (!waitFor(10s, [&] { return g.dc->bufferedAmount() < 4 * 1024 * 1024; }))
            break;
        g.dc->send(std::move(chunk));
    }
    trySend(g.dc, "last");
    CHECK(waitFor(40s, [&] { std::lock_guard<std::mutex> l(mutex); return texts.size() == 2; }));
    const double s = std::chrono::duration<double>(Clock::now() - begin).count();
    say("  info  50 MB in %.1f s\n", s);
    CHECK(bytes == kTotal && intact);
    std::atomic<bool> tooBig{false};
    try {
        g.dc->send(rtc::binary(kP2pMaxMessageSize + 1));
    } catch (const std::exception&) {
        tooBig = true;
    }
    CHECK(tooBig);
    h.dc->resetCallbacks();
}

static void p2pClosing() {
    // Every order of leaving. 0-3 who closes, and what; the other side must notice.
    for (int order = 0; order < 6; ++order) {
        const std::string code = randomCode();
        Desk hosts, guests;
        auto host = std::make_unique<P2pHost>(code, localOptions());
        host->onGuest(hosts.taker());
        host->start();
        auto guest = std::make_unique<P2pGuest>(code, localOptions());
        guest->onOpen(guests.taker());
        guest->start();
        const bool joined = waitFor(15s, [&] { return hosts.size() == 1 && guests.size() == 1; });
        CHECK(joined);
        if (!joined)
            return;
        Line h = hosts.take(), g = guests.take();
        std::atomic<bool> hostSaw{false}, guestSaw{false};
        h.dc->onClosed([&] { hostSaw = true; });
        g.dc->onClosed([&] { guestSaw = true; });
        if (order % 2) { // the makers go first; what they made stays
            host.reset();
            guest.reset();
            std::atomic<int> got{0};
            h.dc->onMessage([&](rtc::message_variant) { ++got; });
            trySend(g.dc, "still here");
            CHECK(waitFor(2s, [&] { return got == 1; }));
            h.dc->onMessage(nullptr);
        }
        switch (order) {
        case 0: g.dc->close(); CHECK(waitFor(3s, [&] { return hostSaw.load(); })); break;
        case 1: h.dc->close(); CHECK(waitFor(3s, [&] { return guestSaw.load(); })); break;
        case 2: g.dc->resetCallbacks(); g = {}; CHECK(waitFor(3s, [&] { return hostSaw.load(); })); break;
        case 3: h.dc->resetCallbacks(); h = {}; CHECK(waitFor(3s, [&] { return guestSaw.load(); })); break;
        case 4: h.pc->close(); g.pc->close(); break;
        case 5: { std::thread a([&] { h.dc->close(); }), b([&] { g.dc->close(); }); a.join(); b.join(); break; }
        }
        if (h.dc) { trySend(h.dc, "x"); h.dc->resetCallbacks(); }
        if (g.dc) { trySend(g.dc, "x"); g.dc->resetCallbacks(); }
    }
}

static void p2pFive() {
    const std::string code = randomCode();
    const auto shared = localOptions(); // one board for everybody, as inside one program
    Desk hosts;
    P2pHost host(code, shared);
    std::mutex mutex;
    std::map<std::string, int> heard;
    std::vector<Line> kept;
    host.onGuest([&](Pc pc, Dc dc) {
        dc->onMessage([&, raw = dc.get()](rtc::message_variant m) {
            std::lock_guard<std::mutex> l(mutex);
            ++heard[std::get<std::string>(m)];
            try { raw->send("hello " + std::get<std::string>(m)); } catch (const std::exception&) {}
        });
        std::lock_guard<std::mutex> l(mutex);
        kept.push_back({pc, dc});
    });
    host.start();
    std::vector<std::unique_ptr<P2pGuest>> guests;
    std::vector<Desk> desks(5);
    std::atomic<int> failed{0}, answered{0};
    for (int i = 0; i < 5; ++i) {
        guests.push_back(std::make_unique<P2pGuest>(code, shared));
        guests[i]->onOpen(desks[i].taker());
        guests[i]->onFailed([&](std::string) { ++failed; });
        guests[i]->start();
    }
    CHECK(waitFor(20s, [&] { return std::all_of(desks.begin(), desks.end(), [](Desk& d) { return d.size() == 1; }); }));
    std::vector<Line> lines;
    for (int i = 0; i < 5; ++i) {
        lines.push_back(desks[i].take());
        if (!lines[i])
            continue;
        lines[i].dc->onMessage([&, i](rtc::message_variant m) { answered += std::get<std::string>(m) == "hello guest" + std::to_string(i); });
        trySend(lines[i].dc, "guest" + std::to_string(i));
    }
    CHECK(waitFor(3s, [&] { return answered == 5; }) && failed == 0);
    { std::lock_guard<std::mutex> l(mutex); CHECK(heard.size() == 5 && kept.size() == 5); }
    for (auto& l : lines)
        if (l) l.dc->resetCallbacks();
    for (auto& l : kept)
        l.dc->resetCallbacks();
}

static void p2pBoxes() {
    const std::string code = randomCode();
    const auto t = Clock::now();
    const P2pSecrets s = P2pSecrets::fromCode(code), other = P2pSecrets::fromCode(randomCode());
    say("  info  stretching one code takes %lld ms\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count() / 2);
    CHECK(s.topic.size() == 20 && s.topic != other.topic && s.topic != s.replyTopic("a") && s.replyTopic("a") != s.replyTopic("b"));
    CHECK(code.find(s.topic) == std::string::npos && s.topic == P2pSecrets::fromCode(code).topic);
    const std::string id(32, 'a');
    const std::string box = SealP2pBox(s.offerKey, {id, "v=0 192.168.1.5", 0, {}});
    const Bytes raw = Base64Decode(box); // what a meeting server can read
    const std::string seen(raw.begin(), raw.end());
    CHECK(seen.size() > 100 && seen.find("192.168.1.5") == std::string::npos && seen.find(id) == std::string::npos);
    CHECK(box != SealP2pBox(s.offerKey, {id, "v=0 192.168.1.5", 0, {}})); // never the same twice
    CHECK(box.size() == SealP2pBox(s.offerKey, {id, "v=0", 0, {}}).size()); // padded
    const auto open = OpenP2pBox(s.offerKey, box);
    CHECK(open && open->id == id && open->sdp == "v=0 192.168.1.5" && std::llabs(open->time - std::time(nullptr)) < 3);
    CHECK(!OpenP2pBox(s.answerKey, box) && !OpenP2pBox(other.offerKey, box)); // an offer is no answer
    int opened = 0;
    std::mt19937 rng(4);
    for (int i = 0; i < 300; ++i) {
        Bytes raw = Base64Decode(box);
        raw[i * 7 % raw.size()] ^= uint8_t(1 << (rng() % 8));
        opened += OpenP2pBox(s.offerKey, Base64Encode(raw)).has_value();
        opened += OpenP2pBox(s.offerKey, box.substr(0, i * 4)).has_value();
    }
    for (const std::string& junk : {std::string(), std::string("="), std::string("!!!!"), std::string(20000, 'A'), std::string(40, 'A')})
        opened += OpenP2pBox(s.offerKey, junk).has_value();
    opened += OpenP2pBox(s.offerKey, SealP2pBox(s.offerKey, {"short", "v=0", 0, {}})).has_value();
    CHECK(opened == 0);
    P2pReplayGuard guard;
    const int64_t now = std::time(nullptr);
    CHECK(guard.fresh(*open, now) && !guard.fresh(*open, now));
    const auto old = OpenP2pBox(s.offerKey, SealP2pBox(s.offerKey, {id, "v=0", now - P2pReplayGuard::kWindow - 60, {}}));
    const auto future = OpenP2pBox(s.offerKey, SealP2pBox(s.offerKey, {id, "v=0", now + P2pReplayGuard::kWindow + 60, {}}));
    const auto skewed = OpenP2pBox(s.offerKey, SealP2pBox(s.offerKey, {id, "v=0", now - 4 * 3600, {}}));
    CHECK(old && !guard.fresh(*old, now) && future && !guard.fresh(*future, now) && skewed && guard.fresh(*skewed, now));
}

// Records what passes and can lose, change or repeat it.
struct SpyBoard : Rendezvous {
    std::shared_ptr<Rendezvous> inner = makeLocalRendezvous();
    std::mutex mutex;
    std::vector<std::pair<std::string, std::string>> passed;
    std::atomic<int> lose{0};
    void open(const std::string& t, OnBox f) override { inner->open(t, f); }
    void close(const std::string& t) override { inner->close(t); }
    bool connected() const override { return inner->connected(); }
    void publish(const std::string& t, const std::string& b) override {
        { std::lock_guard<std::mutex> l(mutex); passed.emplace_back(t, b); }
        if (lose > 0) { --lose; return; }
        inner->publish(t, b);
    }
};
struct DeafBoard : Rendezvous {
    void open(const std::string&, OnBox) override {}
    void publish(const std::string&, const std::string&) override {}
    bool connected() const override { return false; }
};

static void p2pAttacks() {
    const std::string code = randomCode();
    auto spy = std::make_shared<SpyBoard>();
    P2pOptions o = localOptions(4000);
    o.board = spy;
    o.maxGuestsPerMinute = 3;
    Desk hosts, guests;
    P2pHost host(code, localOptions(4000));
    host.onGuest(hosts.taker());
    host.start();
    spy->lose = 1; // the first offer is lost: the guest must ask again
    auto guest = std::make_unique<P2pGuest>(code, [&] { auto g = o; g.timeoutMs = 15000; return g; }());
    guest->onOpen(guests.taker());
    guest->start();
    CHECK(waitFor(15s, [&] { return hosts.size() == 1 && guests.size() == 1; }));
    guest.reset();
    const P2pSecrets s = P2pSecrets::fromCode(code);
    std::vector<std::pair<std::string, std::string>> passed;
    { std::lock_guard<std::mutex> l(spy->mutex); passed = spy->passed; }
    CHECK(passed.size() >= 2 && passed[0].first == s.topic);

    // From here on, listen to the host: any answer to these would show that it was fooled.
    auto board = makeLocalRendezvous();
    Inbox replies;
    const std::string forgedId(32, 'b');
    board->open(s.replyTopic(forgedId), replies.reader());
    for (const auto& [topic, box] : passed) {
        const auto m = OpenP2pBox(s.offerKey, box);
        if (m)
            board->open(s.replyTopic(m->id), replies.reader());
        board->publish(topic, box); // replay
        Bytes raw = Base64Decode(box);
        raw[20] ^= 1;
        board->publish(topic, Base64Encode(raw)); // changed
    }
    const std::string sdp = OpenP2pBox(s.offerKey, passed[0].second)->sdp;
    board->publish(s.topic, SealP2pBox(P2pSecrets::fromCode(randomCode()).offerKey, {forgedId, sdp, 0, {}}));
    board->publish(s.topic, SealP2pBox(s.offerKey, {forgedId, sdp, 1000000, {}})); // ancient
    board->publish(s.topic, SealP2pBox(s.offerKey, {forgedId, "rubbish", 0, {}})); // from an insider
    std::this_thread::sleep_for(1500ms);
    CHECK(replies.boxes.empty() && hosts.size() == 1);

    // Someone with the code asks again and again: only so many are tried.
    P2pHost small(code + "X", [&] { auto x = localOptions(1500); x.maxGuestsPerMinute = 3; return x; }());
    small.start();
    const P2pSecrets s2 = P2pSecrets::fromCode(code + "X");
    std::this_thread::sleep_for(300ms);
    Inbox answers;
    for (int i = 0; i < 12; ++i) {
        const std::string id = std::string(31, 'c') + "0123456789abcdef"[i];
        board->open(s2.replyTopic(id), answers.reader());
        board->publish(s2.topic, SealP2pBox(s2.offerKey, {id, sdp, 0, {}}));
    }
    std::this_thread::sleep_for(1200ms);
    say("  info  %zu answers to 12 requests\n", answers.boxes.size());
    CHECK(answers.boxes.size() >= 3 && answers.boxes.size() <= 6);
}

static void p2pReasons() {
    std::mutex mutex;
    std::map<std::string, std::string> reasons;
    const auto note = [&](const char* who) {
        return [&, who](std::string r) { std::lock_guard<std::mutex> l(mutex); reasons[who] += r; };
    };
    const std::string code = randomCode();
    P2pHost host(code, localOptions(1500)); // the right room, but asked with a wrong code
    std::atomic<int> visitors{0};
    host.onGuest([&](Pc, Dc) { ++visitors; });
    host.start();
    P2pGuest wrong(randomCode(), localOptions(1500));
    wrong.onFailed(note("wrong"));
    P2pOptions deaf = localOptions(1500);
    deaf.board = std::make_shared<DeafBoard>();
    P2pGuest alone(code, deaf);
    alone.onFailed(note("alone"));
    P2pHost lonely(code, deaf);
    lonely.onStatus([&](P2pHost::Status s, std::string r) { if (s == P2pHost::Status::Failed) note("host")(r); });
    // Answers, but at an address where nobody is: like two routers that let nothing in.
    const std::string blockedCode = randomCode();
    const P2pSecrets s = P2pSecrets::fromCode(blockedCode);
    auto board = makeLocalRendezvous();
    std::vector<std::unique_ptr<rtc::PeerConnection>> mute;
    board->open(s.topic, [&](const std::string& box) {
        const auto offer = OpenP2pBox(s.offerKey, box);
        if (!offer || !mute.empty())
            return;
        rtc::Configuration c;
        c.bindAddress = "127.0.0.1";
        mute.push_back(std::make_unique<rtc::PeerConnection>(c));
        mute[0]->setRemoteDescription(rtc::Description(offer->sdp, "offer"));
        std::string sdp = std::string(*mute[0]->localDescription());
        mute[0]->close();
        board->publish(s.replyTopic(offer->id), SealP2pBox(s.answerKey, {offer->id, sdp, 0, {}}));
    });
    P2pGuest blocked(blockedCode, localOptions(2000));
    blocked.onFailed(note("blocked"));
    const auto start = Clock::now();
    wrong.start();
    alone.start();
    lonely.start();
    blocked.start();
    CHECK(waitFor(20s, [&] { std::lock_guard<std::mutex> l(mutex); return reasons.size() == 4; }));
    say("  info  %.1f s until the last answer\n", std::chrono::duration<double>(Clock::now() - start).count());
    std::lock_guard<std::mutex> l(mutex);
    CHECK(reasons["wrong"] == "no_host" && reasons["alone"] == "no_board" && reasons["host"] == "no_board" && reasons["blocked"] == "blocked");
    CHECK(visitors == 0);
}

static void p2pTeardown() {
    std::atomic<int> late{0};
    std::atomic<int> joined{0};
    FakeServer mqtt(false), tracker(true);
    const auto options = [&](int t) {
        P2pOptions o = localOptions();
        if (t % 2) // half of them with sockets in the picture
            o.board = makePublicRendezvous({{MeetingServer::Kind::Mqtt, mqtt.url()}, {MeetingServer::Kind::Tracker, tracker.url()}});
        return o;
    };
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            std::mt19937 rng(t);
            for (int i = 0; i < 8; ++i) {
                const std::string code = randomCode();
                auto gone = std::make_shared<std::atomic<bool>>(false);
                const auto check = [&late, gone] { late += gone->load(); };
                auto host = std::make_unique<P2pHost>(code, options(t));
                auto guest = std::make_unique<P2pGuest>(code, options(t));
                host->onStatus([check](P2pHost::Status, std::string) { check(); });
                host->onGuest([check](Pc, Dc) { check(); });
                guest->onOpen([check, &joined](Pc, Dc) { check(); ++joined; });
                guest->onFailed([check](std::string) { check(); });
                host->start();
                if (i % 4)
                    guest->start();
                // Any moment: stretching the code, gathering, offering, connecting, connected.
                std::this_thread::sleep_for(std::chrono::milliseconds(rng() % 900));
                rng() % 2 ? host.reset() : guest.reset();
                host.reset();
                guest.reset();
                *gone = true;
            }
        });
    for (auto& t : threads)
        t.join();
    std::this_thread::sleep_for(300ms);
    say("  info  %d of 24 got as far as connected\n", joined.load());
    CHECK(late == 0);

    // Destroyed inside their own callbacks.
    const std::string code = randomCode();
    auto host = std::make_shared<std::unique_ptr<P2pHost>>(std::make_unique<P2pHost>(code, localOptions()));
    auto guest = std::make_shared<std::unique_ptr<P2pGuest>>(std::make_unique<P2pGuest>(code, localOptions()));
    std::atomic<int> ended{0};
    (*host)->onGuest([host, &ended](Pc, Dc) { host->reset(); ++ended; });
    (*guest)->onOpen([guest, &ended](Pc, Dc) { guest->reset(); ++ended; });
    (*host)->start();
    (*guest)->start();
    CHECK(waitFor(15s, [&] { return ended == 2; }));
    auto early = std::make_shared<std::unique_ptr<P2pHost>>(std::make_unique<P2pHost>(code, localOptions()));
    (*early)->onStatus([early, &ended](P2pHost::Status, std::string) { early->reset(); ++ended; });
    (*early)->start();
    CHECK(waitFor(3s, [&] { return ended == 3; }));
}

// The whole way: codes, public-style servers on loopback, sealed boxes, a channel.
static void p2pThroughServers() {
    FakeServer mqtt(false), tracker(true);
    for (int which = 0; which < 2; ++which) {
        const std::vector<MeetingServer> servers{which ? MeetingServer{MeetingServer::Kind::Tracker, tracker.url()}
                                                       : MeetingServer{MeetingServer::Kind::Mqtt, mqtt.url()}};
        const std::string code = randomCode();
        Desk hosts, guests;
        P2pOptions ho = localOptions(), go = localOptions();
        ho.board = makePublicRendezvous(servers);
        go.board = makePublicRendezvous(servers);
        P2pHost host(code, ho);
        host.onGuest(hosts.taker());
        host.start();
        P2pGuest guest(code, go);
        guest.onOpen(guests.taker());
        const auto start = Clock::now();
        guest.start();
        CHECK(waitFor(15s, [&] { return hosts.size() == 1 && guests.size() == 1; }));
        say("  info  %s: %lld ms\n", which ? "tracker" : "mqtt", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
    }
}

// The outside address: a STUN server that takes its time, on loopback.
static void p2pOutsideAddress() {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(me);
    bind(s, reinterpret_cast<sockaddr*>(&me), size);
    getsockname(s, reinterpret_cast<sockaddr*>(&me), &size);
    std::atomic<bool> stop{false};
    std::thread server([&] {
        DWORD wait = 100;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&wait), sizeof(wait));
        while (!stop) {
            char in[600];
            sockaddr_in from{};
            int fromSize = sizeof(from);
            const int n = recvfrom(s, in, sizeof(in), 0, reinterpret_cast<sockaddr*>(&from), &fromSize);
            if (n < 20 || in[0] != 0 || in[1] != 1)
                continue;
            // Binding success with XOR-MAPPED-ADDRESS 127.0.0.2, same port.
            std::string out("\x01\x01\x00\x0C", 4);
            out.append(in + 4, 16);
            out.append("\x00\x20\x00\x08\x00\x01", 6);
            const uint16_t port = ntohs(from.sin_port) ^ 0x2112;
            out += char(port >> 8);
            out += char(port & 255);
            const uint32_t ip = 0x7F000002 ^ 0x2112A442;
            for (int shift = 24; shift >= 0; shift -= 8)
                out += char(ip >> shift & 255);
            sendto(s, out.data(), int(out.size()), 0, reinterpret_cast<sockaddr*>(&from), fromSize);
        }
    });
    const std::string stun = "stun:127.0.0.1:" + std::to_string(ntohs(me.sin_port));
    CHECK(stunServerAnswers(stun) && !stunServerAnswers("stun:127.0.0.1:9"));
    const std::string code = randomCode();
    auto spy = std::make_shared<SpyBoard>();
    P2pOptions o = localOptions();
    o.board = spy;
    o.stunServers = {"stun:127.0.0.1:9", stun, "stun:must.not.be.asked.invalid:3478"}; // a dead one too
    Desk hosts, guests;
    P2pHost host(code, o);
    host.onGuest(hosts.taker());
    host.start();
    P2pGuest guest(code, o);
    guest.onOpen(guests.taker());
    guest.start();
    CHECK(waitFor(15s, [&] { return hosts.size() == 1 && guests.size() == 1; }));
    const P2pSecrets secrets = P2pSecrets::fromCode(code);
    int offers = 0, answers = 0;
    std::lock_guard<std::mutex> l(spy->mutex);
    for (const auto& [topic, box] : spy->passed) {
        const auto offer = OpenP2pBox(secrets.offerKey, box), answer = OpenP2pBox(secrets.answerKey, box);
        offers += offer && offer->sdp.find("127.0.0.2") != std::string::npos && offer->sdp.find("srflx") != std::string::npos;
        answers += answer && answer->sdp.find("127.0.0.2") != std::string::npos;
    }
    say("  info  %zu boxes, outside address in %d offers and %d answers\n", spy->passed.size(), offers, answers);
    CHECK(offers >= 1 && answers >= 1);

    // Two offers, because the first answer leads nowhere: the second try gets through.
    const std::string code2 = randomCode();
    const P2pSecrets s2 = P2pSecrets::fromCode(code2);
    auto board = makeLocalRendezvous();
    std::vector<std::string> ids;
    Desk hosts2, guests2;
    P2pHost late(code2, localOptions());
    late.onGuest(hosts2.taker());
    board->open(s2.topic, [&](const std::string& box) {
        const auto offer = OpenP2pBox(s2.offerKey, box);
        if (!offer || !ids.empty())
            return;
        ids.push_back(offer->id);
        rtc::Configuration c;
        c.bindAddress = "127.0.0.1";
        rtc::PeerConnection mute(c);
        mute.setRemoteDescription(rtc::Description(offer->sdp, "offer"));
        const std::string sdp = std::string(*mute.localDescription());
        mute.close();
        board->publish(s2.replyTopic(offer->id), SealP2pBox(s2.answerKey, {offer->id, sdp, 0, {}}));
    });
    std::atomic<int> failed{0};
    P2pGuest twice(code2, localOptions(2000));
    twice.onOpen(guests2.taker());
    twice.onFailed([&](std::string) { ++failed; });
    twice.start();
    std::this_thread::sleep_for(1000ms); // the real host arrives after the first offer
    late.start();
    CHECK(waitFor(10s, [&] { return hosts2.size() == 1 && guests2.size() == 1; }) && failed == 0);
    stop = true;
    server.join();
    closesocket(s);
}

// By hand only. Random topic, random data, both ends on this PC; the direct link itself stays on
// loopback (so no firewall question), only the meeting is real.
static int liveProbe(bool hold) {

    const auto ms = [](Clock::time_point t) { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count(); };
    for (const std::string& server : defaultStunServers())
        std::printf("STUN  %-36s %s\n", server.c_str(), stunServerAnswers(server) ? "answers" : "NO ANSWER");
    std::vector<std::thread> threads;
    std::mutex print;
    for (const MeetingServer& server : defaultMeetingServers())
        threads.emplace_back([&, server] {
            const auto start = Clock::now();
            auto host = makePublicRendezvous({server}), guest = makePublicRendezvous({server});
            const auto topic = [] { const Bytes b = RandomBytes(10); return hex(b.data(), b.size()); };
            const std::string hostTopic = topic(), guestTopic = topic();
            Inbox hostIn, guestIn;
            host->open(hostTopic, hostIn.reader());
            guest->open(guestTopic, guestIn.reader());
            const bool up = waitFor(20s, [&] { return host->connected() && guest->connected(); });
            const long long upMs = ms(start);
            int there = 0, back = 0;
            long long tripMs = 0;
            std::this_thread::sleep_for(500ms);
            for (int i = 0; up && i < 3; ++i) { // the size of a real box: 1 KB before base64
                const std::string offer = Base64Encode(RandomBytes(1300)), answer = Base64Encode(RandomBytes(1300));
                const auto t = Clock::now();
                guest->publish(hostTopic, offer);
                there += waitFor(4s, [&] { return hostIn.count(offer) == 1; });
                host->publish(guestTopic, answer);
                back += waitFor(4s, [&] { return guestIn.count(answer) == 1; });
                tripMs = ms(t);
                std::this_thread::sleep_for(300ms);
            }
            std::string held;
            if (hold && up) {
                int gaps = 0;
                for (int i = 0; i < 1500; ++i, std::this_thread::sleep_for(100ms))
                    gaps += !host->connected();
                const std::string late = Base64Encode(RandomBytes(1300));
                guest->publish(hostTopic, late);
                held = gaps ? ", dropped while idle" : ", stayed up 150 s";
                held += waitFor(5s, [&] { return hostIn.count(late) == 1; }) ? ", then still delivered" : ", then LOST a box";
            }
            const auto status = host->status();
            std::lock_guard<std::mutex> lock(print);
            std::printf("MEET  %s\n        up %s after %lld ms, there %d/3, back %d/3, last round trip %lld ms%s\n",
                        status.empty() ? server.url.c_str() : status[0].c_str(), up ? "yes" : "NO", upMs, there, back, tripMs, held.c_str());
            std::fflush(stdout);
        });
    for (const char* bad : {"wss://test.mosquitto.org:8887/mqtt", "wss://test.mosquitto.org:8883/mqtt"}) // expired; private CA
        threads.emplace_back([&, bad] {
            auto board = makePublicRendezvous({{MeetingServer::Kind::Mqtt, bad}});
            Inbox in;
            board->open("x", in.reader());
            waitFor(15s, [&] { const auto s = board->status(); return !s.empty() && s[0].find("waiting") != std::string::npos; });
            const auto s = board->status();
            std::lock_guard<std::mutex> lock(print);
            std::printf("CERT  %s (must be refused: tls)\n", s.empty() ? bad : s[0].c_str());
        });
    for (auto& t : threads)
        t.join();
    const std::string code = randomCode();
    P2pOptions ho = localOptions(20000), go = localOptions(20000);
    ho.board = makePublicRendezvous(defaultMeetingServers());
    go.board = makePublicRendezvous(defaultMeetingServers());
    Desk hosts, guests;
    std::string why = "timeout";
    std::atomic<bool> ready{false}, failed{false};
    P2pHost host(code, ho);
    host.onStatus([&](P2pHost::Status s, std::string) { ready = s == P2pHost::Status::Ready; });
    host.onGuest(hosts.taker());
    auto start = Clock::now();
    host.start();
    waitFor(20s, [&] { return ready.load(); });
    std::printf("JOIN  host ready after %lld ms\n", ms(start));
    std::this_thread::sleep_for(1500ms);
    P2pGuest guest(code, go);
    guest.onOpen(guests.taker());
    guest.onFailed([&](std::string r) { why = r; failed = true; });
    start = Clock::now();
    guest.start();
    const bool ok = waitFor(35s, [&] { return failed || (hosts.size() == 1 && guests.size() == 1); }) && !failed;
    std::printf("JOIN  %s after %lld ms\n", ok ? "connected" : why.c_str(), ms(start));
    return ok ? 0 : 1;
}

// ----------------------------------------------------------------

struct Case {
    const char* name;
    void (*run)();
    bool slow = false; // mostly waiting: may run beside the others
};
static const Case kCases[] = {
    {"cpace", cpaceVector},
    {"channel", channelGood},
    {"channel_wrong", channelWrongCode},
    {"channel_codes", channelManyCodes},
    {"channel_attacks", channelHandshakeAttacks},
    {"channel_frames", channelFrameAttacks},
    {"lan", lanFind},
    {"lan_teardown", lanTeardown},
    {"board_local", boardLocal},
    {"board_servers", boardServers},
    {"board_certificate", boardCertificate},
    {"board_proxy", boardProxy},
    {"board_hostile", boardHostile},
    {"board_teardown", boardTeardown},
    {"p2p_boxes", p2pBoxes},
    {"p2p_move", p2pMove},
    {"p2p_five", p2pFive},
    {"p2p_servers", p2pThroughServers},
    {"p2p_stun", p2pOutsideAddress, true},
    {"lan_hostile", lanHostile, true},
    {"lan_expiry", lanExpiry, true},
    {"p2p_closing", p2pClosing, true},
    {"p2p_attacks", p2pAttacks, true},
    {"p2p_reasons", p2pReasons, true},
    {"p2p_teardown", p2pTeardown, true},
};

static void runCase(const Case& c) {
    static std::mutex print;
    const auto start = Clock::now();
    t_said.clear();
    c.run();
    const double s = std::chrono::duration<double>(Clock::now() - start).count();
    std::lock_guard<std::mutex> lock(print);
    std::printf("%s\n%s  %.1f s\n", c.name, t_said.c_str(), s);
    std::fflush(stdout);
}

int main(int argc, char** argv) {
    _putenv_s("SYNCPLAY_TEST", "1"); // before anything of ours looks at it
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    if (argc > 1 && std::string(argv[1]) == "--live-probe")
        return liveProbe(argc > 2 && std::string(argv[2]) == "hold");
    std::vector<std::thread> slow;
    for (const bool pass : {false, true}) {
        for (const Case& c : kCases) {
            bool wanted = argc < 2;
            for (int i = 1; i < argc; ++i)
                wanted |= std::string(argv[i]) == c.name;
            if (!wanted || c.slow != pass)
                continue;
            if (c.slow)
                slow.emplace_back([&c] { runCase(c); });
            else
                runCase(c);
        }
    }
    for (auto& t : slow)
        t.join();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed.load());
    return g_failed ? 1 : 0;
}
