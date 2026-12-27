#include "rendezvous.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <set>

#include <nlohmann/json.hpp>

#include "../core/logging.h"
#include "../core/net_proxy.h"
#include "../core/test_mode.h"
#include "crypto_box.h"
#include "worker_loop.h"
#include "wss_client.h"

using nlohmann::json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// Chosen by what the operators say themselves (December 2026):
//  - The WebTorrent trackers are offered to everybody: openwebtorrent.com calls its own "free for
//    anyone to use" and lists webtorrent.dev as "free, no strings attached".
//  - test.mosquitto.org: "free to use it for any application", but not to be abused or relied on.
// Left out on purpose: broker.emqx.io (not for production), broker.hivemq.com (short tests),
// mqtt.eclipseprojects.io (no commercial use; for people evaluating MQTT), tracker.novage.com.ua
// (not for production) and tracker.btorrent.xyz (its name pointed to 127.0.0.1 when checked).
std::vector<MeetingServer> defaultMeetingServers() {
    using Kind = MeetingServer::Kind;
    return {
        {Kind::Tracker, "wss://tracker.openwebtorrent.com"},
        {Kind::Tracker, "wss://tracker.webtorrent.dev"},
        {Kind::Mqtt, "wss://test.mosquitto.org:8081/mqtt"},
    };
}

namespace {

constexpr size_t kMaxBox = 16 * 1024;
constexpr auto kOutboxLife = 15s; // a server that connects late still gets what was just published
constexpr int kMaxBoxesPerSecond = 100;

std::string RandomText(size_t size) {
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::string out;
    while (out.size() < size)
        for (uint8_t b : RandomBytes(size))
            if (b < 252 && out.size() < size) // 252 = 7 * 36: every letter equally likely
                out += alphabet[b % 36];
    return out;
}

// ---------------------------------------------------------------- local board

class LocalBoard : public Rendezvous {
public:
    LocalBoard() {
        std::lock_guard<std::mutex> lock(hub().mutex);
        std::erase_if(hub().doors, [](const auto& door) { return door.expired(); });
        hub().doors.push_back(m);
    }
    ~LocalBoard() override { m->loop.stop(); }

    void open(const std::string& topic, OnBox onBox) override {
        std::lock_guard<std::mutex> lock(m->mutex);
        m->topics.emplace(topic, std::move(onBox));
    }
    void close(const std::string& topic) override {
        std::lock_guard<std::mutex> lock(m->mutex);
        m->topics.erase(topic);
    }
    bool connected() const override { return true; }
    std::vector<std::string> status() const override { return {"local board"}; }

    void publish(const std::string& topic, const std::string& box) override {
        std::vector<std::shared_ptr<Door>> doors;
        {
            std::lock_guard<std::mutex> lock(hub().mutex);
            for (const auto& weak : hub().doors)
                if (auto door = weak.lock())
                    doors.push_back(std::move(door));
        }
        for (const auto& door : doors)
            door->loop.post([weak = std::weak_ptr<Door>(door), topic, box] {
                const auto self = weak.lock();
                if (!self)
                    return;
                std::vector<OnBox> readers;
                {
                    std::lock_guard<std::mutex> lock(self->mutex);
                    const auto [from, to] = self->topics.equal_range(topic);
                    for (auto it = from; it != to; ++it)
                        readers.push_back(it->second);
                }
                for (const OnBox& read : readers)
                    if (read)
                        read(box);
            });
    }

private:
    struct Door {
        std::mutex mutex;
        std::multimap<std::string, OnBox> topics;
        WorkerLoop loop;
    };
    struct Hub {
        std::mutex mutex;
        std::vector<std::weak_ptr<Door>> doors;
    };
    static Hub& hub() {
        static Hub instance;
        return instance;
    }
    std::shared_ptr<Door> m = std::make_shared<Door>();
};

// ---------------------------------------------------------------- one public server

struct Outgoing {
    uint64_t number;
    Clock::time_point expires;
    std::string topic, box;
};

// What the board and its servers share. Used on the board's thread only.
struct Shared {
    WorkerLoop::Handle loop;
    std::map<std::string, Rendezvous::OnBox> topics;
    std::deque<Outgoing> outbox;
    uint64_t published = 0;
    std::function<void(const std::string& topic, const std::string& box)> received;
    std::function<void()> stateChanged;
};

// Keeps one server connected; the two protocols below say what to send and how to read.
class Server : public std::enable_shared_from_this<Server> {
public:
    Server(std::shared_ptr<Shared> shared, std::string url)
            : m_shared(std::move(shared)), m_url(std::move(url)) {}
    virtual ~Server() { shut(); }

    void connect() {
        m_state = "connecting";
        m_up = false;
        const uint64_t session = ++m_session;
        const auto guarded = [this, session](auto fn) {
            return [weak = weak_from_this(), session, fn](const auto&... args) {
                if (const auto self = weak.lock(); self && self->m_session == session)
                    fn(args...);
            };
        };
        WssClient::Events events;
        events.opened = guarded([this] { onOpened(); });
        events.message = guarded([this](const std::string& data) { onData(data); });
        events.closed = guarded([this](const std::string& reason) { lost(reason); });
        m_socket = WssClient::open(m_url, subprotocol(), GetAppProxy(), m_shared->loop, std::move(events));
    }
    void shut() {
        ++m_session;
        m_up = false;
        if (m_socket)
            m_socket->close();
        m_socket.reset();
    }
    bool up() const { return m_up; }
    std::string describe() const { return m_url + ": " + m_state; }

    virtual void subscribe(const std::string& topic) = 0;
    virtual void unsubscribe(const std::string& topic) = 0;
    // Sends what this server has not had yet.
    void flush() {
        if (!m_up)
            return;
        for (const Outgoing& o : m_shared->outbox)
            if (o.number > m_sent && o.expires > Clock::now())
                publish(o.topic, o.box);
        m_sent = m_shared->published;
    }

protected:
    virtual std::string subprotocol() const = 0;
    virtual void onOpened() = 0;
    virtual void onData(const std::string& data) = 0;
    virtual void publish(const std::string& topic, const std::string& box) = 0;

    void setUp() {
        if (m_up)
            return;
        m_up = true;
        m_upSince = Clock::now();
        m_state = "connected";
        LogInfo("meeting") << m_url << " connected" << std::endl;
        m_shared->stateChanged();
        // Listen first, so that nobody can answer before we hear it.
        for (const auto& [topic, reader] : m_shared->topics)
            subscribe(topic);
        flush();
    }
    void lost(const std::string& reason) {
        // A connection that held for a while was fine: start again soon.
        if (m_up && Clock::now() - m_upSince > 30s)
            m_backoff = 1s;
        shut();
        m_state = "waiting (" + reason + ")";
        LogInfo("meeting") << m_url << " lost: " << reason << std::endl;
        m_shared->stateChanged();
        // Spread out, so that a server coming back is not met by everybody at once.
        const auto wait = m_backoff + std::chrono::milliseconds(RandomBytes(1)[0] * m_backoff.count() / 512);
        m_backoff = std::min<std::chrono::milliseconds>(m_backoff * 2, 60s);
        every(wait, [this] { connect(); return false; });
    }
    // Runs fn after `wait` and again as long as it returns true, for this connection only.
    void every(std::chrono::milliseconds wait, std::function<bool()> fn) {
        m_shared->loop.post([weak = weak_from_this(), session = m_session, wait, fn = std::move(fn)] {
            if (const auto self = weak.lock(); self && self->m_session == session && fn())
                self->every(wait, fn);
        }, wait);
    }
    void send(std::string data, bool text) {
        if (m_socket)
            m_socket->send(std::move(data), text);
    }

    const std::shared_ptr<Shared> m_shared;

private:
    const std::string m_url;
    std::shared_ptr<WssClient> m_socket;
    std::string m_state = "idle";
    bool m_up = false;
    uint64_t m_session = 0;
    uint64_t m_sent = 0;
    Clock::time_point m_upSince{};
    std::chrono::milliseconds m_backoff{1000};
};

// MQTT 3.1.1, quality of service 0 (send once, may be lost), nothing retained.
class MqttServer : public Server {
public:
    using Server::Server;

    void subscribe(const std::string& topic) override {
        if (up())
            packet(0x82, nextId() + field(topic) + '\0');
    }
    void unsubscribe(const std::string& topic) override {
        if (up())
            packet(0xA2, nextId() + field(topic));
    }

protected:
    std::string subprotocol() const override { return "mqtt"; }

    void onOpened() override {
        m_input.clear();
        m_quiet = false;
        std::string body = field("MQTT");
        body += '\x04';                          // 3.1.1
        body += '\x02';                          // clean session, no name or password
        body += '\0';
        body += static_cast<char>(kKeepAlive);
        packet(0x10, body + field(RandomText(20)));
    }

    void publish(const std::string& topic, const std::string& box) override {
        packet(0x30, field(topic) + box);
    }

    // Packets may arrive split or several in one frame.
    void onData(const std::string& data) override {
        m_input += data;
        m_quiet = false;
        size_t at = 0;
        while (m_input.size() - at >= 2) {
            size_t size = 0, head = 1;
            for (int shift = 0;; shift += 7) {
                if (shift > 21)
                    return lost("bad packet");
                if (at + head >= m_input.size()) {
                    size = std::string::npos;
                    break;
                }
                const auto b = static_cast<uint8_t>(m_input[at + head++]);
                size |= size_t{b & 0x7Fu} << shift;
                if (!(b & 0x80))
                    break;
            }
            if (size == std::string::npos)
                break;
            if (size > 64 * 1024)
                return lost("bad packet");
            if (m_input.size() - at - head < size)
                break;
            if (!onPacket(static_cast<uint8_t>(m_input[at]), m_input.substr(at + head, size)))
                return; // the connection is gone, and m_input with it
            at += head + size;
        }
        m_input.erase(0, at);
    }

private:
    static constexpr int kKeepAlive = 60;

    static std::string field(const std::string& text) {
        std::string out;
        out += static_cast<char>(text.size() >> 8);
        out += static_cast<char>(text.size() & 0xFF);
        return out + text;
    }
    std::string nextId() {
        m_id = m_id == 0xFFFF ? 1 : m_id + 1;
        return {static_cast<char>(m_id >> 8), static_cast<char>(m_id & 0xFF)};
    }
    void packet(uint8_t type, const std::string& body) {
        std::string out(1, static_cast<char>(type));
        size_t n = body.size();
        do {
            out += static_cast<char>((n & 0x7F) | (n > 0x7F ? 0x80 : 0));
            n >>= 7;
        } while (n);
        send(out + body, false);
    }

    bool onPacket(uint8_t header, const std::string& body) {
        switch (header >> 4) {
        case 2: // CONNACK
            if (body.size() < 2 || body[1] != 0) {
                lost("refused " + std::to_string(body.size() < 2 ? -1 : static_cast<uint8_t>(body[1])));
                return false;
            }
            every(std::chrono::seconds(kKeepAlive / 2), [this] {
                if (m_quiet) { // no answer to the last ping, nor anything else
                    lost("no answer");
                    return false;
                }
                m_quiet = true;
                packet(0xC0, {});
                return true;
            });
            setUp();
            return true;
        case 3: { // PUBLISH
            if (body.size() < 2)
                return true;
            const size_t size = static_cast<uint8_t>(body[0]) << 8 | static_cast<uint8_t>(body[1]);
            const size_t start = 2 + size + ((header & 0x06) ? 2 : 0);
            if (body.size() >= start)
                m_shared->received(body.substr(2, size), body.substr(start));
            return true;
        }
        default: // SUBACK, UNSUBACK, PINGRESP
            return true;
        }
    }

    std::string m_input;
    uint16_t m_id = 0;
    bool m_quiet = false;
};

// The WebTorrent tracker protocol: JSON messages that hand WebRTC offers to other members of a
// "swarm". A topic is the swarm's name and a box travels where the offer's text would be.
class TrackerServer : public Server {
public:
    using Server::Server;

    void subscribe(const std::string& topic) override {
        if (up())
            announce(topic, "started", json::array());
    }
    void unsubscribe(const std::string& topic) override {
        if (up())
            announce(topic, "stopped", json::array());
    }

protected:
    std::string subprotocol() const override { return {}; }

    void onOpened() override {
        m_peer = RandomText(20);
        setUp();
        reannounceIn(110);
    }

    void publish(const std::string& topic, const std::string& box) override {
        // The tracker gives each offer to one member of its choice, never to all: enough copies
        // that the one who matters gets one. Duplicates are dropped at the other end.
        json offers = json::array();
        for (int i = 0; i < kCopies; ++i)
            offers.push_back({{"offer_id", RandomText(20)}, {"offer", {{"type", "offer"}, {"sdp", box}}}});
        announce(topic, "started", offers);
        // Publishing made us a member too. Leave, or later boxes would come to us instead.
        if (!m_shared->topics.count(topic))
            announce(topic, "stopped", json::array());
    }

    void onData(const std::string& data) override {
        const json message = json::parse(data, nullptr, false);
        if (!message.is_object())
            return;
        try {
            if (const auto reason = message.find("failure reason"); reason != message.end()) {
                LogDebug("meeting") << describe() << ": " << reason->dump().substr(0, 200) << std::endl;
                return;
            }
            const auto offer = message.find("offer");
            if (offer != message.end() && offer->is_object()) {
                m_shared->received(message.at("info_hash").get<std::string>(),
                                  offer->at("sdp").get<std::string>());
            } else if (const auto interval = message.find("interval");
                       interval != message.end() && interval->is_number()) {
                m_interval = static_cast<int>(std::clamp(interval->get<double>(), 30.0, 600.0));
            }
        } catch (const std::exception&) {
            // not a message of the shape we asked for
        }
    }

private:
    static constexpr int kCopies = 4;

    void announce(const std::string& topic, const char* event, const json& offers) {
        json message{{"action", "announce"}, {"info_hash", topic.substr(0, 20)}, {"peer_id", m_peer},
                     {"uploaded", 0}, {"downloaded", 0}, {"left", 1}, {"event", event}};
        if (*event && std::string_view(event) != "stopped") {
            message["numwant"] = offers.size();
            message["offers"] = offers;
        }
        send(message.dump(), true);
    }
    void reannounceIn(int seconds) {
        every(std::chrono::seconds(seconds), [this] {
            for (const auto& [topic, reader] : m_shared->topics)
                announce(topic, "update", json::array());
            reannounceIn(m_interval);
            return false;
        });
    }

    std::string m_peer;
    int m_interval = 110;
};

// ---------------------------------------------------------------- all public servers

class PublicBoard : public Rendezvous {
public:
    explicit PublicBoard(const std::vector<MeetingServer>& servers) : m(std::make_shared<Impl>()) {
        const auto shared = m->shared;
        shared->loop = m->loop.handle();
        // A reader may destroy the board in the middle of these: hold on to it until they return.
        shared->stateChanged = [weak = std::weak_ptr<Impl>(m)] {
            if (const auto impl = weak.lock())
                impl->updateState();
        };
        shared->received = [weak = std::weak_ptr<Impl>(m)](const std::string& topic, const std::string& box) {
            if (const auto impl = weak.lock())
                impl->received(topic, box);
        };
        for (const MeetingServer& s : servers)
            m->servers.push_back(s.kind == MeetingServer::Kind::Mqtt
                                     ? std::static_pointer_cast<Server>(std::make_shared<MqttServer>(shared, s.url))
                                     : std::make_shared<TrackerServer>(shared, s.url));
    }
    ~PublicBoard() override {
        m->closed = true;
        m->loop.stop();
        // The thread is gone, or this is it: closing the sockets here is safe.
        for (const auto& server : m->servers)
            server->shut();
    }

    void start() override {
        run([](Impl& impl) { impl.start(); });
    }
    void open(const std::string& topic, OnBox onBox) override {
        run([topic, onBox = std::move(onBox)](Impl& impl) {
            const bool known = impl.shared->topics.count(topic) > 0;
            impl.shared->topics[topic] = onBox;
            impl.start();
            if (!known)
                for (const auto& server : impl.servers)
                    server->subscribe(topic);
        });
    }
    void close(const std::string& topic) override {
        run([topic](Impl& impl) {
            if (impl.shared->topics.erase(topic))
                for (const auto& server : impl.servers)
                    server->unsubscribe(topic);
        });
    }
    void publish(const std::string& topic, const std::string& box) override {
        if (box.empty() || box.size() > kMaxBox)
            return;
        run([topic, box](Impl& impl) {
            auto& outbox = impl.shared->outbox;
            const auto now = Clock::now();
            while (!outbox.empty() && outbox.front().expires < now)
                outbox.pop_front();
            outbox.push_back({++impl.shared->published, now + kOutboxLife, topic, box});
            impl.start();
            for (const auto& server : impl.servers)
                server->flush();
        });
    }
    bool connected() const override { return m->connected; }
    std::vector<std::string> status() const override {
        std::lock_guard<std::mutex> lock(m->mutex);
        return m->status;
    }

private:
    struct Impl {
        std::shared_ptr<Shared> shared = std::make_shared<Shared>();
        std::vector<std::shared_ptr<Server>> servers;
        bool started = false;
        std::atomic<bool> connected{false};
        std::atomic<bool> closed{false};
        mutable std::mutex mutex; // status
        std::vector<std::string> status;
        std::set<Bytes> seen;
        std::deque<Bytes> seenOrder;
        Clock::time_point second{};
        std::map<std::string, int> inSecond;
        WorkerLoop loop; // last, so that its thread ends before the rest goes

        void start() {
            if (std::exchange(started, true))
                return;
            for (const auto& server : servers)
                server->connect();
            updateState();
        }
        void updateState() {
            connected = std::any_of(servers.begin(), servers.end(), [](const auto& s) { return s->up(); });
            std::lock_guard<std::mutex> lock(mutex);
            status.clear();
            for (const auto& server : servers)
                status.push_back(server->describe());
        }
        void received(const std::string& topic, const std::string& box) {
            const auto reader = shared->topics.find(topic);
            if (closed || reader == shared->topics.end() || box.empty() || box.size() > kMaxBox)
                return;
            const auto now = Clock::now();
            if (now - second > 1s) {
                second = now;
                inSecond.clear();
            }
            if (++inSecond[topic] > kMaxBoxesPerSecond) // a flooded topic does not silence the others
                return;
            Bytes text(topic.begin(), topic.end());
            text.push_back(0);
            text.insert(text.end(), box.begin(), box.end());
            Bytes hash = Sha512(text);
            hash.resize(16);
            if (!seen.insert(hash).second)
                return;
            seenOrder.push_back(std::move(hash));
            if (seenOrder.size() > 2048) {
                seen.erase(seenOrder.front());
                seenOrder.pop_front();
            }
            const OnBox onBox = reader->second; // the reader may close the topic
            if (onBox)
                onBox(box);
        }
    };

    template <typename Fn>
    void run(Fn fn) {
        m->loop.post([weak = std::weak_ptr<Impl>(m), fn = std::move(fn)] {
            if (const auto impl = weak.lock(); impl && !impl->closed)
                fn(*impl);
        });
    }

    std::shared_ptr<Impl> m;
};

} // namespace

std::shared_ptr<Rendezvous> makePublicRendezvous() {
    if (TestMode())
        return makeLocalRendezvous();
    return makePublicRendezvous(defaultMeetingServers());
}

std::shared_ptr<Rendezvous> makePublicRendezvous(std::vector<MeetingServer> servers) {
    return std::make_shared<PublicBoard>(servers);
}

std::shared_ptr<Rendezvous> makeLocalRendezvous() {
    return std::make_shared<LocalBoard>();
}
