#include "lan_discovery.h"

#include <winsock2.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

#include "../core/logging.h"
#include "../core/string_utils.h"
#include "../core/test_mode.h"
#include "../core/utf.h"

using nlohmann::json;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

const std::string& LanAppName() {
    static const std::string name = [] {
        if (!TestMode())
            return std::string("syncplay");
        const std::string net = EnvValue(L"SYNCPLAY_TEST_NET");
        return "syncplay-test-" + (net.empty() ? std::to_string(GetCurrentProcessId()) : net);
    }();
    return name;
}

namespace {

// Hyper-V, WSL and Docker reserve blocks of ports from 49152 up, often this first one, and then
// nobody can open it. Listeners take the first port they get; senders use both.
constexpr uint16_t kPorts[] = {49153, 39153};
constexpr uint32_t kLoopback = 0x7F000001;
constexpr uint32_t kLoopbackGroup = 0xEFFF5350; // 239.255.83.80, only ever on 127.0.0.1
constexpr size_t kMaxPacket = 1200;             // one unfragmented datagram
constexpr auto kAnnounceEvery = 3s;
constexpr auto kAskEvery = 5s;
constexpr auto kForgetAfter = 10s;
constexpr auto kAdaptersEvery = 5s;
constexpr size_t kMaxRooms = 64;
constexpr size_t kMaxRoomsPerAddress = 8;

bool IsPrivate(uint32_t ip) {
    return (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8 || (ip >> 16) == 0xA9FE;
}

std::string AddressText(uint32_t ip) {
    return std::to_string(ip >> 24) + '.' + std::to_string(ip >> 16 & 255) + '.' +
           std::to_string(ip >> 8 & 255) + '.' + std::to_string(ip & 255);
}

sockaddr_in Endpoint(uint32_t ip, uint16_t port) {
    sockaddr_in out{};
    out.sin_family = AF_INET;
    out.sin_addr.s_addr = htonl(ip);
    out.sin_port = htons(port);
    return out;
}

class Socket {
public:
    Socket() = default;
    explicit Socket(SOCKET s) : m_s(s) {}
    Socket(Socket&& other) noexcept : m_s(std::exchange(other.m_s, INVALID_SOCKET)) {}
    Socket& operator=(Socket&& other) noexcept {
        std::swap(m_s, other.m_s);
        return *this;
    }
    ~Socket() {
        if (m_s != INVALID_SOCKET)
            closesocket(m_s);
    }
    operator SOCKET() const { return m_s; }
    bool valid() const { return m_s != INVALID_SOCKET; }

private:
    SOCKET m_s = INVALID_SOCKET;
};

template <typename T>
bool SetOption(SOCKET s, int level, int name, const T& value) {
    return setsockopt(s, level, name, reinterpret_cast<const char*>(&value), sizeof(value)) == 0;
}

Socket NewSocket() {
    Socket s(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (!s.valid())
        return s;
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    // Without this, one "port unreachable" answer makes the next receive fail.
    BOOL off = FALSE;
    DWORD bytes = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &off, sizeof(off), nullptr, 0,
             &bytes, nullptr, nullptr);
    return s;
}

// Receives what others send to everybody. Shared by every SyncPlay on this PC: broadcasts and
// multicasts reach all sockets on the port.
Socket OpenListener(bool loopbackOnly) {
    for (uint16_t port : kPorts) {
        Socket s = NewSocket();
        if (!s.valid())
            return s;
        SetOption(s, SOL_SOCKET, SO_REUSEADDR, BOOL{TRUE});
        const sockaddr_in local = Endpoint(loopbackOnly ? kLoopback : INADDR_ANY, port);
        if (bind(s, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0)
            continue;
        if (loopbackOnly) {
            ip_mreq group{};
            group.imr_multiaddr.s_addr = htonl(kLoopbackGroup);
            group.imr_interface.s_addr = htonl(kLoopback);
            if (!SetOption(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, group))
                continue;
        }
        return s;
    }
    return {};
}

// One socket per adapter, so each packet leaves through that adapter with its own address on it.
struct Outlet {
    Socket socket;
    uint32_t address = 0;
    uint32_t mask = 0;
    uint32_t everybody = 0;

    void send(const std::string& packet, uint32_t ip, uint16_t port) const {
        const sockaddr_in to = Endpoint(ip, port);
        sendto(socket, packet.data(), static_cast<int>(packet.size()), 0,
               reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    }
    void broadcast(const std::string& packet) const {
        for (uint16_t port : kPorts)
            send(packet, everybody, port);
    }
};

std::vector<Outlet> OpenOutlets(bool loopbackOnly, const std::vector<LanAdapter>& adapters) {
    std::vector<Outlet> out;
    const auto add = [&](uint32_t address, uint32_t mask, uint32_t everybody) {
        Outlet o{NewSocket(), address, mask, everybody};
        const sockaddr_in local = Endpoint(address, 0);
        if (!o.socket.valid() ||
            bind(o.socket, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0)
            return;
        if (loopbackOnly) {
            in_addr via{};
            via.s_addr = htonl(kLoopback);
            SetOption(o.socket, IPPROTO_IP, IP_MULTICAST_IF, via);
            SetOption(o.socket, IPPROTO_IP, IP_MULTICAST_TTL, DWORD{0});
            SetOption(o.socket, IPPROTO_IP, IP_MULTICAST_LOOP, DWORD{1});
        } else {
            SetOption(o.socket, SOL_SOCKET, SO_BROADCAST, BOOL{TRUE});
        }
        out.push_back(std::move(o));
    };
    if (loopbackOnly)
        add(kLoopback, 0xFF000000, kLoopbackGroup);
    else
        for (const LanAdapter& a : adapters)
            add(a.address, a.mask, a.address | ~a.mask);
    return out;
}

// Sockets, the thread that serves them, and when it wakes up. Announcer and browser differ only
// in what they do with a packet and on a tick.
class Node : public std::enable_shared_from_this<Node> {
public:
    explicit Node(bool loopbackOnly) : m_loopbackOnly(loopbackOnly || TestMode()) {
        WSADATA wsa{};
        m_winsock = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
        m_network = WSACreateEvent();
        m_wake = WSACreateEvent();
    }
    virtual ~Node() {
        m_outlets.clear();
        m_listener = Socket();
        WSACloseEvent(m_network);
        WSACloseEvent(m_wake);
        if (m_winsock)
            WSACleanup();
    }

    bool start() {
        m_listener = OpenListener(m_loopbackOnly);
        if (m_listener.valid())
            WSAEventSelect(m_listener, m_network, FD_READ);
        else
            LogWarn("lan") << "Discovery port is not available: " << WSAGetLastError() << std::endl;
        refreshAdapters();
        // No adapter yet (Wi-Fi still connecting) is fine: they are looked at again and again.
        if (!m_listener.valid() && m_outlets.empty())
            return false;
        m_thread = std::thread([self = shared_from_this()] { self->run(); });
        return true;
    }

    // From another thread: returns when the thread is gone. From its own callback: it ends
    // right after the callback.
    void stop() {
        m_stop = true;
        WSASetEvent(m_wake);
        if (!m_thread.joinable())
            return;
        if (m_thread.get_id() == std::this_thread::get_id())
            m_thread.detach();
        else
            m_thread.join();
    }

    void wake() { WSASetEvent(m_wake); }

protected:
    virtual void onPacket(const json& packet, const sockaddr_in& from) = 0;
    virtual Clock::time_point onTick(Clock::time_point now) = 0; // returns when to tick next
    virtual void onStopping() {}

    void broadcast(const json& packet) const {
        const std::string text = packet.dump(-1, ' ', false, json::error_handler_t::replace);
        for (const Outlet& o : m_outlets)
            o.broadcast(text);
    }
    void answer(const json& packet, uint32_t to, uint16_t port) const {
        const std::string text = packet.dump(-1, ' ', false, json::error_handler_t::replace);
        for (const Outlet& o : m_outlets)
            if ((to & o.mask) == (o.address & o.mask))
                return o.send(text, to, port);
    }
    bool stopping() const { return m_stop; }
    // Whom to count packets against: the PC, or on loopback, where all share one address, the
    // program.
    uint64_t sender(const sockaddr_in& from) const {
        return uint64_t{ntohl(from.sin_addr.s_addr)} << 16 | (m_loopbackOnly ? from.sin_port : 0);
    }

private:
    // Only neighbours count: an address on the same subnet as one of our adapters. That leaves
    // out every public address, and nobody can use us to flood somebody elsewhere.
    bool isNeighbour(uint32_t ip) const {
        if (m_loopbackOnly)
            return (ip >> 24) == 127;
        return IsPrivate(ip) && std::any_of(m_outlets.begin(), m_outlets.end(), [&](const Outlet& o) {
                   return (ip & o.mask) == (o.address & o.mask) && ip != o.everybody;
               });
    }

    // A flood costs its sender's own packets first, then everybody's.
    bool overLimit(uint64_t from, Clock::time_point now) {
        if (now - m_rateStart >= 1s) {
            m_rateStart = now;
            m_rate.clear();
            m_rateTotal = 0;
        }
        if (m_rateTotal >= 400 || ++m_rate[from] > 40)
            return true;
        ++m_rateTotal;
        return false;
    }

    void refreshAdapters() {
        if (m_loopbackOnly) {
            if (m_outlets.empty())
                m_outlets = OpenOutlets(true, {});
        } else {
            std::vector<LanAdapter> now = lanAdapters();
            if (now == m_adapters && m_outlets.size() == now.size())
                return;
            m_adapters = std::move(now);
            m_outlets = OpenOutlets(false, m_adapters);
        }
        for (const Outlet& o : m_outlets)
            WSAEventSelect(o.socket, m_network, FD_READ);
        m_adaptersChanged = true;
    }

    void receive(SOCKET s) {
        char buffer[kMaxPacket + 1];
        // Bounded, so a flood cannot keep the thread here; the event is set again below.
        for (int i = 0; i < 64 && !m_stop; ++i) {
            sockaddr_in from{};
            int fromSize = sizeof(from);
            const int size = recvfrom(s, buffer, sizeof(buffer), 0,
                                      reinterpret_cast<sockaddr*>(&from), &fromSize);
            if (size < 0) {
                if (WSAGetLastError() == WSAEMSGSIZE)
                    continue; // larger than anything we send
                return;
            }
            const uint32_t ip = ntohl(from.sin_addr.s_addr);
            if (size == 0 || size > static_cast<int>(kMaxPacket) || !isNeighbour(ip) ||
                overLimit(sender(from), Clock::now()))
                continue;
            const json packet = json::parse(buffer, buffer + size, nullptr, false);
            if (!packet.is_object())
                continue;
            const auto app = packet.find("app"), version = packet.find("v");
            if (app == packet.end() || *app != LanAppName() || version == packet.end() ||
                !version->is_number_integer() || *version < 2)
                continue;
            try {
                onPacket(packet, from);
            } catch (const std::exception&) {
                // a field of the wrong type
            }
        }
        WSASetEvent(m_network);
    }

    void run() {
        auto nextAdapters = Clock::now() + kAdaptersEvery;
        while (!m_stop) {
            const auto now = Clock::now();
            if (now >= nextAdapters) {
                refreshAdapters();
                nextAdapters = now + kAdaptersEvery;
            }
            const auto next = std::min(onTick(now), nextAdapters);
            m_adaptersChanged = false;
            if (m_stop)
                break;
            const auto wait = std::chrono::ceil<std::chrono::milliseconds>(next - Clock::now());
            const HANDLE events[] = {m_wake, m_network};
            WSAWaitForMultipleEvents(2, events, FALSE,
                                     static_cast<DWORD>(std::clamp<int64_t>(wait.count(), 0, 60000)),
                                     FALSE);
            WSAResetEvent(m_wake);
            WSAResetEvent(m_network);
            if (m_listener.valid())
                receive(m_listener);
            for (size_t i = 0; i < m_outlets.size() && !m_stop; ++i)
                receive(m_outlets[i].socket);
        }
        onStopping();
    }

protected:
    bool m_adaptersChanged = false;

private:
    const bool m_loopbackOnly;
    bool m_winsock = false;
    std::atomic<bool> m_stop{false};
    WSAEVENT m_network = nullptr;
    WSAEVENT m_wake = nullptr;
    Socket m_listener;
    std::vector<LanAdapter> m_adapters;
    std::vector<Outlet> m_outlets;
    std::map<uint64_t, int> m_rate;
    int m_rateTotal = 0;
    Clock::time_point m_rateStart{};
    std::thread m_thread;
};

json Packet(const char* type) {
    return {{"app", LanAppName()}, {"v", 2}, {"t", type}};
}

// One line of printable text.
std::string Clean(std::string text, size_t maxBytes) {
    std::erase_if(text, [](unsigned char c) { return c < 0x20 || c == 0x7F; });
    TruncateUtf8(text, maxBytes);
    return Trim(text);
}

bool IsRoomId(const std::string& id) {
    return id.size() >= 8 && id.size() <= 32 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
           });
}

} // namespace

std::vector<LanAdapter> lanAdapters() {
    std::vector<LanAdapter> out;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && result == ERROR_BUFFER_OVERFLOW; ++i) {
        buffer.resize(size);
        result = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != NO_ERROR)
        return out;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        // Broadcast needs an Ethernet-like link: cable, Wi-Fi, and virtual LANs people build
        // with friends (ZeroTier, Radmin). WireGuard-style tunnels have no hardware address.
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
            a->IfType == IF_TYPE_PPP || a->IfType == IF_TYPE_TUNNEL || a->PhysicalAddressLength != 6)
            continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr);
            const uint32_t ip = ntohl(sa->sin_addr.s_addr);
            if (u->DadState != IpDadStatePreferred || !IsPrivate(ip) || u->OnLinkPrefixLength < 8 ||
                u->OnLinkPrefixLength > 30)
                continue;
            out.push_back({a->FriendlyName ? Utf8FromWide(a->FriendlyName) : std::string(), ip,
                           0xFFFFFFFFu << (32 - u->OnLinkPrefixLength)});
        }
    }
    return out;
}

struct LanAnnouncer::Impl : Node {
    using Node::Node;

    std::mutex mutex;
    LanRoom room;
    uint16_t relayPort = 0;
    bool changed = true;
    Clock::time_point nextAnnounce{};
    Clock::time_point lastAnnounce{};
    std::map<uint64_t, Clock::time_point> answered;

    json describe() {
        std::lock_guard<std::mutex> lock(mutex);
        json out = Packet("room");
        out["id"] = room.id;
        out["name"] = Clean(room.name, 64);
        out["title"] = Clean(room.title, 160);
        out["people"] = std::clamp(room.people, 1, 99);
        out["port"] = relayPort;
        return out;
    }

    void onPacket(const json& packet, const sockaddr_in& from) override {
        if (packet.at("t") != "ask" || ntohs(from.sin_port) < 1024)
            return;
        // One answer per asker and moment is enough, whatever they send.
        const auto now = Clock::now();
        auto& last = answered[sender(from)];
        if (now - last < 150ms)
            return;
        last = now;
        answer(describe(), ntohl(from.sin_addr.s_addr), ntohs(from.sin_port));
        if (answered.size() > 256)
            answered.clear();
    }

    Clock::time_point onTick(Clock::time_point now) override {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (changed || m_adaptersChanged) {
                nextAnnounce = std::min(nextAnnounce, lastAnnounce + 300ms);
                changed = false;
            }
        }
        if (now >= nextAnnounce) {
            broadcast(describe());
            lastAnnounce = now;
            nextAnnounce = now + kAnnounceEvery;
        }
        return nextAnnounce;
    }

    void onStopping() override {
        json bye = Packet("bye");
        bye["id"] = describe()["id"];
        broadcast(bye);
    }
};

LanAnnouncer::LanAnnouncer() = default;
LanAnnouncer::~LanAnnouncer() {
    stop();
}

bool LanAnnouncer::start(const LanRoom& room, uint16_t relayPort, bool loopbackOnly) {
    stop();
    if (!relayPort || !IsRoomId(room.id))
        return false;
    m = std::make_shared<Impl>(loopbackOnly);
    m->room = room;
    m->relayPort = relayPort;
    if (!m->start())
        m.reset();
    return m != nullptr;
}

void LanAnnouncer::update(const LanRoom& room) {
    if (!m)
        return;
    {
        std::lock_guard<std::mutex> lock(m->mutex);
        const std::string id = m->room.id; // stays the same for the life of the room
        m->room = room;
        m->room.id = id;
        m->changed = true;
    }
    m->wake();
}

void LanAnnouncer::stop() {
    if (auto impl = m)
        impl->stop();
    m.reset();
}

struct LanBrowser::Impl : Node {
    using Node::Node;

    struct Entry {
        LanRoom room;
        uint32_t from = 0;
        Clock::time_point seen{};
        uint64_t sender = 0;
    };
    mutable std::mutex mutex;
    std::vector<Entry> entries;
    std::function<void()> onChange;
    Clock::time_point nextAsk{};
    int asked = 0;
    bool changed = false;

    void onPacket(const json& packet, const sockaddr_in& source) override {
        const uint32_t from = ntohl(source.sin_addr.s_addr);
        const std::string type = packet.at("t").get<std::string>();
        if (type != "room" && type != "bye")
            return;
        LanRoom room;
        room.id = packet.at("id").get<std::string>();
        if (!IsRoomId(room.id))
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto entry = std::find_if(entries.begin(), entries.end(),
                                        [&](const Entry& e) { return e.room.id == room.id; });
        if (type == "bye") {
            if (entry != entries.end() && entry->from == from) {
                entries.erase(entry);
                changed = true;
            }
            return;
        }
        const int64_t port = packet.at("port").get<int64_t>();
        if (port < 1 || port > 65535)
            return;
        room.name = Clean(packet.at("name").get<std::string>(), 64);
        room.title = Clean(packet.value("title", std::string()), 160);
        room.people = static_cast<int>(std::clamp<int64_t>(packet.value("people", int64_t{1}), 1, 99));
        room.address = "ws://" + AddressText(from) + ':' + std::to_string(port);

        const auto now = Clock::now();
        if (entry != entries.end()) {
            // A PC with cable and Wi-Fi is heard from two addresses. The first keeps the room
            // while it is alive, which also stops others from taking the room over.
            if (entry->from != from && now - entry->seen < kAnnounceEvery + 2s)
                return;
            const LanRoom& old = entry->room;
            changed |= old.name != room.name || old.title != room.title ||
                       old.people != room.people || old.address != room.address;
            *entry = {std::move(room), from, now, sender(source)};
            return;
        }
        const auto same = std::count_if(entries.begin(), entries.end(),
                                        [&](const Entry& e) { return e.sender == sender(source); });
        if (entries.size() >= kMaxRooms || static_cast<size_t>(same) >= kMaxRoomsPerAddress)
            return;
        entries.push_back({std::move(room), from, now, sender(source)});
        changed = true;
    }

    Clock::time_point onTick(Clock::time_point now) override {
        if (now >= nextAsk || m_adaptersChanged) {
            // The announcements alone would do; asking makes rooms appear at once. The first
            // question may be lost, so repeat it soon.
            broadcast(Packet("ask"));
            nextAsk = now + (++asked < 3 ? Clock::duration(700ms) : Clock::duration(kAskEvery));
        }
        auto next = nextAsk;
        bool tell = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const size_t before = entries.size();
            std::erase_if(entries, [&](const Entry& e) { return now - e.seen >= kForgetAfter; });
            for (const Entry& e : entries)
                next = std::min(next, e.seen + kForgetAfter);
            tell = std::exchange(changed, false) || entries.size() != before;
        }
        if (tell && onChange && !stopping())
            onChange();
        return next;
    }
};

LanBrowser::LanBrowser() = default;
LanBrowser::~LanBrowser() {
    stop();
}

bool LanBrowser::start(bool loopbackOnly, std::function<void()> onChange) {
    stop();
    m = std::make_shared<Impl>(loopbackOnly);
    m->onChange = std::move(onChange);
    if (!m->start())
        m.reset();
    return m != nullptr;
}

void LanBrowser::stop() {
    // `m` stays until the thread is gone: onChange may be reading rooms() right now.
    if (auto impl = m)
        impl->stop();
    m.reset();
}

std::vector<LanRoom> LanBrowser::rooms() const {
    std::vector<LanRoom> out;
    if (!m)
        return out;
    std::lock_guard<std::mutex> lock(m->mutex);
    for (const auto& e : m->entries)
        out.push_back(e.room);
    return out;
}
