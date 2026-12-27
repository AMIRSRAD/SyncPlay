#include "signaling_server.h"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <random>
#include <unordered_set>

#include "../core/json_utils.h"
#include "../core/logging.h"
#include "../core/string_utils.h"
#include "../core/port_mapping.h"
#include "../core/test_mode.h"
#include "../core/sha1.h"
#include "../core/utf.h"
#include "room_code.h"

#ifdef _WIN32
#include <winsock2.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>
#endif

namespace {
bool isLinkLocal(uint32_t addr) {
    return (addr & 0xFFFF0000u) == 0xA9FE0000u; // 169.254.0.0/16
}

bool isPrivateIPv4(uint32_t addr) {
    if ((addr & 0xFF000000u) == 0x0A000000u) // 10.0.0.0/8
        return true;
    if ((addr & 0xFFF00000u) == 0xAC100000u) // 172.16.0.0/12
        return true;
    if ((addr & 0xFFFF0000u) == 0xC0A80000u) // 192.168.0.0/16
        return true;
    return false;
}

bool parseIPv4(const std::string& text, uint32_t& out) {
#ifdef _WIN32
    in_addr addr{};
    if (inet_pton(AF_INET, text.c_str(), &addr) != 1)
        return false;
    out = ntohl(addr.S_un.S_addr);
    return true;
#else
    (void)text;
    (void)out;
    return false;
#endif
}

bool isPrivateIPv4Text(const std::string& text) {
    uint32_t addr = 0;
    return parseIPv4(text, addr) && isPrivateIPv4(addr);
}

std::string resolveLocalIPv4() {
    if (TestMode())
        return "127.0.0.1";
#ifdef _WIN32
    ULONG size = 0;
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &size) != ERROR_BUFFER_OVERFLOW)
        return "127.0.0.1";

    std::vector<unsigned char> buffer(size);
    auto* addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size) != NO_ERROR)
        return "127.0.0.1";

    std::string privateCandidate;
    std::string publicCandidate;
    for (auto* adapter = addresses; adapter; adapter = adapter->Next) {
        for (auto* ua = adapter->FirstUnicastAddress; ua; ua = ua->Next) {
            auto* sa = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
            if (!sa)
                continue;
            const uint32_t addr = ntohl(sa->sin_addr.S_un.S_addr);
            if ((addr >> 24) == 127)
                continue;
            if (isLinkLocal(addr))
                continue;

            char out[INET_ADDRSTRLEN] = {};
            if (!inet_ntop(AF_INET, &sa->sin_addr, out, sizeof(out)))
                continue;

            if (isPrivateIPv4(addr)) {
                if (privateCandidate.empty())
                    privateCandidate = out;
            } else if (publicCandidate.empty()) {
                publicCandidate = out;
            }
        }
    }
    if (!privateCandidate.empty())
        return privateCandidate;
    if (!publicCandidate.empty())
        return publicCandidate;
#endif
    return "127.0.0.1";
}

std::vector<SignalingServer::NetworkInterface> enumerateInterfaces() {
    std::vector<SignalingServer::NetworkInterface> result;
#ifdef _WIN32
    ULONG size = 0;
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &size) != ERROR_BUFFER_OVERFLOW)
        return result;

    std::vector<unsigned char> buffer(size);
    auto* addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size) != NO_ERROR)
        return result;

    std::unordered_set<std::string> seen;
    for (auto* adapter = addresses; adapter; adapter = adapter->Next) {
        std::string name;
        if (adapter->FriendlyName) {
            name = Utf8FromWide(adapter->FriendlyName);
            name = Trim(name);
        }
        if (name.empty() && adapter->AdapterName)
            name = Trim(adapter->AdapterName);

        for (auto* ua = adapter->FirstUnicastAddress; ua; ua = ua->Next) {
            auto* sa = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
            if (!sa)
                continue;
            const uint32_t addr = ntohl(sa->sin_addr.S_un.S_addr);
            if ((addr >> 24) == 127)
                continue;
            if (isLinkLocal(addr))
                continue;

            char out[INET_ADDRSTRLEN] = {};
            if (!inet_ntop(AF_INET, &sa->sin_addr, out, sizeof(out)))
                continue;

            const std::string address = out;
            if (seen.find(address) != seen.end())
                continue;
            seen.insert(address);
            result.push_back({name, address});
        }
    }
#endif
    return result;
}

bool hasInterfaceAddress(const std::string& address) {
    const std::string trimmed = Trim(address);
    if (trimmed.empty())
        return false;
    const auto interfaces = enumerateInterfaces();
    return std::any_of(interfaces.begin(), interfaces.end(),
                       [&](const SignalingServer::NetworkInterface& iface) {
                           return iface.address == trimmed;
                       });
}


using nlohmann::json;

constexpr double kAwayMs = 60000.0;       // how long a dropped person is still shown
constexpr double kSilentMs = 8000.0;      // 2.x peers ping every 2 s
constexpr double kNotJoinedMs = 30000.0;  // connected, but said nothing useful
constexpr double kKnockMs = 180000.0;
constexpr size_t kMaxLinks = 256;
constexpr size_t kMaxGuests = 64;
constexpr size_t kMaxKnocks = 8;
constexpr size_t kMaxChatBytes = 8 * 1024;
constexpr size_t kMaxVoiceBytes = 1500;

std::string randomHex(int digits) {
    static const char hex[] = "0123456789abcdef";
    std::random_device rng;
    std::string out;
    for (int i = 0; i < digits; ++i)
        out.push_back(hex[rng() & 15u]);
    return out;
}

bool isHex(const std::string& text, size_t digits) {
    return text.size() == digits && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::array<uint8_t, 8> pidBytes(const std::string& pid) {
    std::array<uint8_t, 8> out{};
    const auto digit = [](char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; };
    if (isHex(pid, 16)) {
        for (size_t i = 0; i < 8; ++i)
            out[i] = static_cast<uint8_t>(digit(pid[2 * i]) << 4 | digit(pid[2 * i + 1]));
    }
    return out;
}

std::string text(const json& j, const char* key, size_t maxBytes) {
    std::string value = JsonValue(j, key, std::string());
    TruncateUtf8(value, maxBytes);
    return value;
}

double number(const json& j, const char* key, double fallback) {
    const double value = JsonValue(j, key, fallback);
    return std::isfinite(value) ? value : fallback;
}

// Codes and passwords ignore case, spaces and dashes.
std::string codeKey(const std::string& code) {
    return ToLower(NormalizeRoomCode(code));
}
} // namespace

SignalingServer::SignalingServer() = default;

SignalingServer::~SignalingServer() {
    stop();
}

namespace {
constexpr int kMaxWrongCodes = 10;
constexpr auto kWrongCodeWindow = std::chrono::minutes(5);

// The WebSocket library binds with SO_REUSEADDR, which on Windows lets two
// programs share a port: a second host would look fine and never see a guest.
// A plain bind fails in that case.
bool portIsFree(const char* bindAddress, uint16_t port) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return true;
    bool free = true;
    const SOCKET probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (probe != INVALID_SOCKET) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        inet_pton(AF_INET, bindAddress, &addr.sin_addr);
        free = bind(probe, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
        closesocket(probe);
    }
    WSACleanup();
    return free;
#else
    (void)bindAddress;
    (void)port;
    return true;
#endif
}
} // namespace

bool SignalingServer::start(uint16_t port) {
    stop();
    rtc::WebSocketServer::Configuration cfg;
    cfg.port = port;
    std::string bindAddress = Trim(m_preferredAddress);
    if (!bindAddress.empty() && !hasInterfaceAddress(bindAddress)) {
        LogWarn("signaling") << "Preferred interface unavailable, falling back to all interfaces: "
                             << bindAddress << std::endl;
        bindAddress.clear();
        m_preferredAddress.clear();
    }
    const std::string bindForLog = TestMode() ? "127.0.0.1" : "0.0.0.0"; // tests: no firewall prompt
    cfg.bindAddress = bindForLog;
    LogInfo("signaling") << "Starting signaling server bind " << bindForLog
                         << " requested port " << port
                         << " preferred advertise "
                         << (bindAddress.empty() ? std::string("auto") : bindAddress)
                         << std::endl;
    if (port != 0 && !portIsFree(bindForLog.c_str(), port)) {
        LogWarn("signaling") << "Port " << port << " is in use or reserved" << std::endl;
        return false;
    }
    try {
        m_server = std::make_unique<rtc::WebSocketServer>(cfg);
    } catch (const std::exception& e) {
        LogWarn("signaling") << "Signaling server start failed: " << e.what()
                             << " bind " << bindForLog
                             << " port " << port << std::endl;
        m_server.reset();
        m_port = 0;
        return false;
    } catch (...) {
        LogWarn("signaling") << "Signaling server start failed with unknown error bind "
                             << bindForLog << " port " << port << std::endl;
        m_server.reset();
        m_port = 0;
        return false;
    }
    m_port = m_server->port();
    m_server->onClient([this](std::shared_ptr<rtc::WebSocket> socket) {
        accept(std::move(socket), nullptr);
    });
    LogInfo("signaling") << "Signaling server started on "
                          << (bindAddress.empty() ? std::string("0.0.0.0") : bindAddress)
                          << " port " << m_port << std::endl;
    return m_port > 0;
}

// The host closes the room on purpose. Without this a 2.x guest would wait for the host to come
// back; a 1.x guest does not know the reason and goes on trying, as it always did.
void SignalingServer::sayGoodbye() {
    for (const auto& entry : m_sessions) {
        const auto guests = entry.second->guests; // closing changes the list
        for (const auto& guest : guests) {
            const auto peer = m_peers.find(guest.get());
            if (peer != m_peers.end() && peer->second.v2)
                refuse(guest, "closed");
        }
    }
}

void SignalingServer::stop() {
    if (!m_server)
        return;
    LogInfo("signaling") << "Stopping signaling server port " << m_port << std::endl;
    // No callback may run any more once this returns, not even one that has already begun.
    m_server->stop();
    std::vector<std::shared_ptr<Link>> links;
    {
        std::lock_guard lock(m_fast->mutex);
        for (const auto& entry : m_fast->links) {
            if (auto link = entry.second.lock())
                links.push_back(std::move(link));
        }
        m_fast->links.clear();
        m_fast->peers.clear();
        m_fast->wrongCodes.clear();
        m_fast->trying.clear();
        m_fast->secrets.clear();
    }
    for (const auto& link : links) {
        link->detach();
        link->close();
    }
    m_ranges->setFile({}, {}, 0);
    m_events.clear();
    m_peers.clear();
    m_sessions.clear();
    m_server.reset();
    m_port = 0;
    m_guestControl = true;
}

std::string SignalingServer::createSession(const std::string& wanted) {
    std::string code = NormalizeRoomCode(wanted);
    if (!LooksLikeRoomCode(code) || code.size() != 8 || m_sessions.contains(codeKey(code))) {
        do {
            code = generateCode();
        } while (m_sessions.find(codeKey(code)) != m_sessions.end());
    }

    auto session = std::make_shared<Session>();
    session->codes.push_back(code);
    session->hostKey = randomHex(32);
    m_sessions[codeKey(code)] = session;
    updateSecrets();
    return code;
}

std::string SignalingServer::changeCode(const std::string& oldCode, bool onlyCode) {
    const std::string oldKey = codeKey(oldCode);
    const auto it = m_sessions.find(oldKey);
    if (it == m_sessions.end())
        return {};
    const auto session = it->second;
    std::string code;
    do {
        code = generateCode();
    } while (m_sessions.contains(codeKey(code)));
    m_sessions.erase(it);
    m_sessions[codeKey(code)] = session;
    std::unordered_set<std::string> gone{oldKey};
    if (onlyCode) {
        std::erase_if(session->codes, [&](const std::string& known) {
            const std::string key = codeKey(known);
            if (key != oldKey)
                gone.insert(key);
            return key != oldKey;
        });
        for (const std::string& key : gone)
            m_sessions.erase(key);
    }
    std::replace_if(session->codes.begin(), session->codes.end(),
                    [&](const std::string& known) { return codeKey(known) == oldKey; }, code);
    const std::string news = DumpJson({{"type", "let_in"}, {"code", code}});
    for (auto& [link, peer] : m_peers) {
        if (!gone.contains(peer.code))
            continue;
        peer.code = codeKey(code);
        if (peer.v2)
            peer.link->send(Link::Lane::Control, news);
    }
    updateSecrets();
    return code;
}

std::string SignalingServer::hostKey(const std::string& code) const {
    const auto it = m_sessions.find(codeKey(code));
    return it == m_sessions.end() || !it->second ? std::string() : it->second->hostKey;
}

bool SignalingServer::addAlias(const std::string& alias, const std::string& targetCode) {
    const std::string key = codeKey(alias);
    if (key.empty())
        return false;
    auto targetIt = m_sessions.find(codeKey(targetCode));
    if (targetIt == m_sessions.end())
        return false;

    auto target = targetIt->second;
    auto existing = m_sessions.find(key);
    if (existing != m_sessions.end())
        return existing->second == target;

    target->codes.push_back(alias);
    m_sessions[key] = target;
    updateSecrets();
    return true;
}

void SignalingServer::allowKnocks(bool allow) {
    if (m_allowKnocks == allow)
        return;
    m_allowKnocks = allow;
    updateSecrets();
}

void SignalingServer::updateSecrets() {
    std::vector<std::string> secrets;
    for (const auto& entry : m_sessions) {
        for (const std::string& code : entry.second->codes) {
            const std::string secret = NormalizeRoomCode(code);
            if (std::find(secrets.begin(), secrets.end(), secret) == secrets.end())
                secrets.push_back(secret);
        }
    }
    if (secrets.size() > 3)
        secrets.resize(3);
    if (m_allowKnocks && !secrets.empty())
        secrets.push_back({}); // encrypted, but without a code to prove
    std::lock_guard lock(m_fast->mutex);
    m_fast->secrets = std::move(secrets);
}

bool SignalingServer::isRunning() const {
    return m_server != nullptr;
}

uint16_t SignalingServer::port() const {
    return m_port;
}

std::string SignalingServer::serverUrl() const {
    if (!isRunning())
        return std::string();
    const std::string preferred = Trim(m_preferredAddress);
    std::string host = resolveLocalIPv4();
    if (!preferred.empty() && hasInterfaceAddress(preferred)) {
        const bool autoFoundPrivate = isPrivateIPv4Text(host);
        const bool preferredPrivate = isPrivateIPv4Text(preferred);
        if (preferredPrivate || !autoFoundPrivate)
            host = preferred;
        else
            LogWarn("signaling") << "Preferred interface " << preferred
                                 << " is not a private LAN address; advertising "
                                 << host << " instead" << std::endl;
    }
    return "ws://" + host + ":" + std::to_string(m_port);
}

std::vector<SignalingServer::NetworkInterface> SignalingServer::interfaces() const {
    return enumerateInterfaces();
}

std::string SignalingServer::preferredInterface() const {
    return m_preferredAddress;
}

void SignalingServer::setPreferredInterface(const std::string& address) {
    m_preferredAddress = Trim(address);
}

std::vector<std::string> SignalingServer::lanAddresses() const {
    std::vector<std::string> out;
    const std::string best = serverUrl(); // ws://address:port
    if (best.empty())
        return out;
    out.push_back(best.substr(5, best.rfind(':') - 5));
    if (TestMode())
        return out;
    for (const NetworkInterface& iface : enumerateInterfaces()) {
        if (out.size() < 4 && isPrivateIPv4Text(iface.address) &&
            std::find(out.begin(), out.end(), iface.address) == out.end())
            out.push_back(iface.address);
    }
    return out;
}

void SignalingServer::pumpEvents() {
    m_events.drain();
    if (!m_server)
        return;
    const double now = SteadyNowMs();
    for (auto& entry : m_peers)
        entry.second.link->flush();
    if (shareBacklogBytes() < 1024 * 1024) {
        for (auto& entry : m_peers) {
            if (entry.second.sharePaused)
                setSharePaused(entry.second, false);
        }
    }
    if (now - m_lastSweepMs >= 1000.0)
        sweep(now);
}

void SignalingServer::sweep(double nowMs) {
    // This PC slept or was busy: everyone looks silent, but only because we did not listen.
    const bool wasAsleep = m_lastSweepMs > 0.0 && nowMs - m_lastSweepMs > 4000.0;
    m_lastSweepMs = nowMs;
    std::vector<std::shared_ptr<Link>> gone;
    for (auto& [link, peer] : m_peers) {
        if (wasAsleep)
            peer.link->touch();
        const double silent = nowMs - peer.link->lastHeardMs();
        // Half-open connections: without this, TCP takes minutes to notice. 1.x apps can be
        // silent for long (they stop while a file dialog is open), so they are left alone.
        const bool lost = peer.v2 && !peer.code.empty() && silent > kSilentMs;
        const bool idle = peer.code.empty() &&
                          nowMs - peer.sinceMs > (peer.knocking ? kKnockMs : kNotJoinedMs);
        // Takes nothing at all: a dead line, or somebody who holds up everybody's files.
        // Judged by what has left: the queue of a slow but healthy guest may well be growing.
        const uint64_t backlog = peer.link->queuedBytes(Link::Lane::Share);
        const uint64_t left = peer.shareGiven - std::min(peer.shareGiven, backlog);
        if (wasAsleep || backlog == 0 || left > peer.shareLeft || peer.stuckSince == 0.0)
            peer.stuckSince = nowMs;
        peer.shareLeft = left;
        const bool stuck = nowMs - peer.stuckSince > 15000.0;
        if (lost || idle || stuck)
            gone.push_back(peer.link);
    }
    for (const auto& link : gone) {
        if (m_peers[link.get()].knocking)
            refuse(link, "declined"); // nobody answered
        LogInfo("signaling") << "Dropping silent connection " << link.get() << std::endl;
        onLinkClosed(link.get(), "silent");
        link->close();
    }
    std::unordered_set<Session*> done;
    for (const auto& entry : m_sessions) {
        Session& session = *entry.second;
        if (done.insert(&session).second &&
            std::erase_if(session.away, [&](const Away& a) { return nowMs - a.sinceMs > kAwayMs; }))
            sendPeerUpdate(entry.second);
    }
}

bool SignalingServer::guessingBlocked(const std::string& address) {
    std::lock_guard lock(m_fast->mutex);
    const auto it = m_fast->wrongCodes.find(address);
    if (it == m_fast->wrongCodes.end())
        return false;
    if (std::chrono::steady_clock::now() - it->second.last > kWrongCodeWindow) {
        m_fast->wrongCodes.erase(it);
        return false;
    }
    return it->second.count >= kMaxWrongCodes;
}

void SignalingServer::recordWrongCode(const std::string& address) {
    if (address.empty())
        return; // over the internet: finding the room already took the code
    std::lock_guard lock(m_fast->mutex);
    const auto now = std::chrono::steady_clock::now();
    if (m_fast->wrongCodes.size() > 1024)
        std::erase_if(m_fast->wrongCodes, [&](const auto& entry) {
            return now - entry.second.last > kWrongCodeWindow;
        });
    auto& record = m_fast->wrongCodes[address];
    ++record.count;
    record.last = now;
}

namespace {
// "address:port"; the port differs per connection.
std::string addressOf(const Link& link) {
    const std::string address = link.remoteAddress();
    return address.substr(0, address.rfind(':'));
}

// From this network or this PC, going by the address: not from the internet through the router.
bool isNearby(std::string address) {
    std::erase_if(address, [](char c) { return c == '[' || c == ']'; });
    address = ToLower(address);
    if (address.rfind("::ffff:", 0) == 0)
        address.erase(0, 7);
    if (address.find(':') != std::string::npos)
        return address == "::1" || address.rfind("fe80:", 0) == 0 || address.rfind("fc", 0) == 0 ||
               address.rfind("fd", 0) == 0;
    return !address.empty() && !IsPublicIPv4(address);
}
} // namespace

void SignalingServer::addChannel(std::shared_ptr<rtc::Channel> channel,
                                 std::shared_ptr<rtc::PeerConnection> keepAlive) {
    accept(std::move(channel), std::move(keepAlive));
}

void SignalingServer::accept(std::shared_ptr<rtc::Channel> channel,
                             std::shared_ptr<rtc::PeerConnection> keepAlive) {
    if (!channel)
        return;
    const auto link = std::make_shared<Link>(std::move(channel), std::move(keepAlive));
    {
        std::lock_guard lock(m_fast->mutex);
        std::erase_if(m_fast->links, [](const auto& entry) { return entry.second.expired(); });
        if (m_fast->links.size() >= kMaxLinks)
            return;
        const std::string from = addressOf(*link);
        const auto silent = std::count_if(m_fast->links.begin(), m_fast->links.end(), [&](const auto& entry) {
            const auto other = entry.second.lock();
            return other && !m_fast->inside.contains(entry.first) && addressOf(*other) == from;
        });
        if (silent >= 32) {
            link->close();
            return;
        }
        m_fast->links[link.get()] = link;
    }
    const std::string address = addressOf(*link);
    link->secureAsHost([this, address, raw = link.get()]() -> std::vector<std::string> {
        if (guessingBlocked(address))
            return {};
        std::lock_guard lock(m_fast->mutex);
        // Tries that are still under way count too, or many at once would get past the limit.
        auto& trying = m_fast->trying;
        const auto underWay = std::count_if(trying.begin(), trying.end(),
                                            [&](const auto& entry) { return entry.second == address; });
        const auto wrong = m_fast->wrongCodes.find(address);
        if (underWay + (wrong == m_fast->wrongCodes.end() ? 0 : wrong->second.count) >= 2 * kMaxWrongCodes)
            return {};
        trying[raw] = address;
        return m_fast->secrets;
    });
    // The queue owns the link until the main thread has taken it over.
    m_events.push([this, link]() {
        PeerInfo peer;
        peer.link = link;
        peer.sinceMs = SteadyNowMs();
        m_peers[link.get()] = std::move(peer);
        LogInfo("signaling") << "Client connected " << link.get() << std::endl;
    });
    const std::weak_ptr<Link> weak = link;
    Link::Handlers handlers;
    handlers.text = [this, weak, waiting = std::make_shared<Waiting>()](std::string message) {
        if (const auto self = weak.lock())
            onLinkText(self, std::move(message), waiting);
    };
    handlers.binary = [this, weak](std::vector<uint8_t> data) {
        if (const auto self = weak.lock())
            onLinkBinary(self, std::move(data));
    };
    handlers.closed = [this, weak, address, raw = link.get()](std::string reason) {
        if (reason == "wrong_code")
            recordWrongCode(address);
        {
            std::lock_guard lock(m_fast->mutex);
            m_fast->trying.erase(raw);
        }
        // Weak: a new connection may get the address in memory of one already forgotten.
        m_events.push([this, weak, reason]() {
            if (const auto self = weak.lock())
                onLinkClosed(self.get(), reason);
        });
    };
    handlers.drained = [ranges = m_ranges]() { ranges->onDrained(); };
    link->start(std::move(handlers));
    link->checkClosed();
}

void SignalingServer::onLinkText(const std::shared_ptr<Link>& link, std::string message,
                                 const std::shared_ptr<Waiting>& waiting) {
    if (NestedTooDeep(message))
        return;
    auto j = json::parse(message, nullptr, false);
    if (!j.is_object())
        return;
    if (JsonValue(j, "type", std::string()) == "ping") {
        // RTT probe: echo straight back to the sender with its timestamp intact, plus our
        // clock. From here, not from the queue: waiting there would spoil the measurement.
        // Works pre-join too, so latency is known before the first state message.
        if (message.size() > 512)
            return;
        j["type"] = "pong";
        j["st"] = SteadyNowMs();
        link->send(Link::Lane::Control, DumpJson(j));
        return;
    }
    // Nobody may keep the main thread busy: a few for a stranger, plenty for those inside.
    const int most = [&] {
        std::lock_guard lock(m_fast->mutex);
        m_fast->trying.erase(link.get()); // it can speak, so its code was right
        return m_fast->inside.contains(link.get()) ? 4096 : 32;
    }();
    if (waiting->messages >= most) {
        link->close();
        return;
    }
    ++waiting->messages;
    const auto shared = std::make_shared<json>(std::move(j));
    m_events.push([this, link, shared, waiting]() {
        --waiting->messages;
        onMessage(link, *shared);
    });
}

void SignalingServer::onLinkBinary(const std::shared_ptr<Link>& link, std::vector<uint8_t> data) {
    if (data[0] == 'R') {
        {
            std::lock_guard lock(m_fast->mutex);
            const auto from = m_fast->peers.find(link.get());
            if (from == m_fast->peers.end() || from->second.host)
                return;
        }
        m_ranges->onRequest(link, data);
        return;
    }
    if (data[0] != 'V' || data.size() < 12 || data.size() > kMaxVoiceBytes)
        return;
    std::vector<std::shared_ptr<Link>> targets;
    {
        std::lock_guard lock(m_fast->mutex);
        const auto from = m_fast->peers.find(link.get());
        // 50 packets a second is normal.
        if (from == m_fast->peers.end() || !from->second.inCall ||
            !from->second.voiceRate.allow(SteadyNowMs(), 120.0, 60.0))
            return;
        std::copy(from->second.pid.begin(), from->second.pid.end(), data.begin() + 1);
        for (const auto& entry : m_fast->peers) {
            if (entry.first == link.get() || !entry.second.inCall)
                continue;
            if (auto target = entry.second.link.lock())
                targets.push_back(std::move(target));
        }
    }
    for (const auto& target : targets)
        target->sendBinary(Link::Lane::Voice, data);
}

void SignalingServer::onLinkClosed(Link* link, const std::string& reason) {
    LogInfo("signaling") << "Client disconnected " << link << " " << reason << std::endl;
    {
        std::lock_guard lock(m_fast->mutex);
        m_fast->links.erase(link);
        m_fast->peers.erase(link);
        m_fast->inside.erase(link);
    }
    const auto it = m_peers.find(link);
    if (it == m_peers.end())
        return;
    const PeerInfo peer = std::move(it->second); // alive until the end of this function
    m_peers.erase(it);
    m_ranges->forget(peer.link);
    peer.link->detach();
    if (peer.knocking && m_knocksChanged)
        m_knocksChanged();
    const auto session = m_sessions.find(peer.code);
    if (session == m_sessions.end())
        return;
    if (peer.v2 && peer.role == "guest" && !session->second->banned.contains(peer.pid)) {
        std::erase_if(session->second->away, [&](const Away& a) { return a.pid == peer.pid; });
        if (session->second->away.size() < 32)
            session->second->away.push_back({peer.pid, peer.pidKey, peer.name, SteadyNowMs()});
    }
    leaveSession(link, peer.code);
}

void SignalingServer::leaveSession(Link* link, const std::string& code) {
    const auto found = m_sessions.find(code);
    if (code.empty() || found == m_sessions.end() || !found->second)
        return;
    const auto session = found->second;
    if (session->host.get() == link)
        session->host.reset();
    std::erase_if(session->guests, [link](const auto& guest) { return guest.get() == link; });

    // An empty session is kept: unknown codes are rejected, so dropping it would
    // lock the host out after a brief disconnect. stop() clears everything.
    updateFast();
    sendPeerUpdate(session);
}

void SignalingServer::updateFast() {
    std::lock_guard lock(m_fast->mutex);
    std::unordered_map<Link*, Fast::Entry> next;
    m_fast->inside.clear();
    for (const auto& [raw, peer] : m_peers) {
        if (!peer.code.empty())
            m_fast->inside.insert(raw);
        if (!peer.v2 || peer.code.empty())
            continue;
        Fast::Entry entry;
        entry.link = peer.link;
        entry.pid = pidBytes(peer.pid);
        entry.host = peer.role == "host";
        entry.inCall = peer.inCall;
        if (const auto old = m_fast->peers.find(raw); old != m_fast->peers.end())
            entry.voiceRate = old->second.voiceRate;
        next[raw] = std::move(entry);
    }
    m_fast->peers = std::move(next);
}

void SignalingServer::refuse(const std::shared_ptr<Link>& link, const char* reason) {
    LogWarn("signaling") << "Join rejected; " << reason << std::endl;
    link->send(Link::Lane::Control, DumpJson({{"type", "join_error"}, {"reason", reason}}));
}

void SignalingServer::onMessage(const std::shared_ptr<Link>& link, json& message) {
    // Anything that can reach the port can send anything. A field of the wrong
    // type makes the JSON accessors throw; drop the message, never the app.
    try {
        handleMessage(link, message);
    } catch (const std::exception& e) {
        LogWarn("signaling") << "Dropped malformed message: " << e.what() << std::endl;
    }
}

void SignalingServer::handleJoin(const std::shared_ptr<Link>& link, const json& j) {
    const auto joining = m_peers.find(link.get());
    if (joining == m_peers.end())
        return;
    PeerInfo& info = joining->second;
    const std::string code = codeKey(j.value("code", std::string()));
    const std::string role = ToLower(Trim(j.value("role", std::string())));
    const bool knock = JsonValue(j, "knock", false);
    std::string name = Trim(j.value("name", std::string()));
    TruncateUtf8(name, 64);
    if ((code.empty() && !knock) || (role != "host" && role != "guest"))
        return;
    LogInfo("signaling") << "Join request role " << role << " link " << link.get() << std::endl;

    // Who is this? 2.x peers bring an id of their own and prove it with the key it is made
    // from, so nobody can pose as a person whose id they saw in the list.
    bool v2 = false;
    if (const auto caps = j.find("caps"); caps != j.end() && caps->is_array())
        v2 = std::find(caps->begin(), caps->end(), json("v2")) != caps->end();
    const std::string key = JsonValue(j, "pidKey", std::string());
    std::string pid = JsonValue(j, "pid", std::string());
    const bool proven = isHex(key, 32) && pid == PidFromKey(key);
    if (info.pid.empty()) {
        const bool taken = std::any_of(m_peers.begin(), m_peers.end(), [&](const auto& entry) {
            return entry.second.pid == pid;
        }) || std::any_of(m_sessions.begin(), m_sessions.end(), [&](const auto& s) {
            return std::any_of(s.second->away.begin(), s.second->away.end(), [&](const Away& a) { return a.pid == pid; });
        });
        if (!v2 || !isHex(pid, 16) || (taken && !proven))
            pid = randomHex(16);
        info.pid = pid;
        info.pidKey = proven ? key : std::string();
    }
    info.v2 = v2;
    if (v2)
        link->setSplitting(true);

    const std::string address = addressOf(*link);
    const auto isHostKey = [&](const std::string& wanted) {
        return role == "host" && !hostKey(wanted).empty() &&
               JsonValue(j, "hostKey", std::string()) == hostKey(wanted);
    };
    // Refused even with the right code, or a guesser would still learn it.
    // Someone already inside (renaming, reconnecting) is not guessing.
    if (info.code.empty() && guessingBlocked(address) && !isHostKey(code)) {
        refuse(link, "too_many_attempts");
        onLinkClosed(link.get(), "refused");
        link->close();
        return;
    }
    // Only without any code: a wrong one counts as a guess, whatever else the message says.
    if (knock && code.empty() && info.code.empty() && role == "guest") {
        const auto waiting = std::count_if(m_peers.begin(), m_peers.end(), [](const auto& entry) {
            return entry.second.knocking;
        });
        const bool banned = std::any_of(m_sessions.begin(), m_sessions.end(), [&](const auto& s) {
            return s.second->banned.contains(info.pid);
        });
        if (!m_allowKnocks || !isNearby(address) || m_sessions.empty() || banned ||
            (!info.knocking && waiting >= static_cast<ptrdiff_t>(kMaxKnocks))) {
            refuse(link, "declined");
            return;
        }
        info.name = name;
        info.sinceMs = SteadyNowMs();
        if (!info.knocking) {
            info.knocking = true;
            // Asking again after a drop replaces the old question.
            std::vector<std::shared_ptr<Link>> old;
            for (const auto& entry : m_peers) {
                if (entry.first != link.get() && entry.second.knocking && proven &&
                    entry.second.pid == info.pid)
                    old.push_back(entry.second.link);
            }
            for (const auto& other : old) {
                onLinkClosed(other.get(), "replaced");
                other->close();
            }
        }
        refuse(link, "waiting");
        if (m_knocksChanged)
            m_knocksChanged();
        return;
    }
    const auto found = m_sessions.find(code);
    if (found == m_sessions.end() || !found->second) {
        recordWrongCode(address);
        refuse(link, "unknown_code");
        return;
    }
    if (role == "host" && JsonValue(j, "hostKey", std::string()) != found->second->hostKey) {
        refuse(link, "not_host");
        return;
    }
    if (role == "guest" && info.code.empty()) {
        if (found->second->banned.contains(info.pid)) {
            refuse(link, "removed");
            return;
        }
        if (found->second->guests.size() >= kMaxGuests) {
            refuse(link, "room_full");
            return;
        }
    }
    info.name = name;
    admit(link, code, role);
}

void SignalingServer::admit(const std::shared_ptr<Link>& link, const std::string& code,
                            const std::string& role) {
    const auto session = m_sessions[code];
    // The same person on a new connection: the old one is dead or about to be. Both roads of a
    // race can also get this far; the last one wins.
    const std::string pid = m_peers[link.get()].pid;
    std::vector<std::shared_ptr<Link>> old;
    for (const auto& entry : m_peers) {
        if (entry.first != link.get() && entry.second.pid == pid && !entry.second.code.empty())
            old.push_back(entry.second.link);
    }
    for (const auto& other : old) {
        onLinkClosed(other.get(), "replaced");
        other->close();
    }
    std::erase_if(session->away, [&](const Away& a) { return a.pid == pid; });

    PeerInfo& info = m_peers[link.get()];
    // Moving to another session (or role) leaves the previous one first.
    const auto prev = m_sessions.find(info.code);
    if (prev != m_sessions.end() && (prev->second != session || info.role != role))
        leaveSession(link.get(), info.code);
    const bool wasKnocking = info.knocking;
    const bool isNew = info.code.empty();
    info.knocking = false;
    info.code = code;
    info.role = role;
    if (role == "host") {
        if (session->host && session->host != link)
            session->host->close();
        session->host = link;
    } else if (std::find(session->guests.begin(), session->guests.end(), link) ==
               session->guests.end()) {
        session->guests.push_back(link);
    }
    LogInfo("signaling") << "Joined as " << role << (info.v2 ? " (2.x)" : " (1.x)") << std::endl;
    updateFast();
    sendPeerUpdate(session);
    if (info.v2 && isNew) {
        for (const auto& entry : m_peers) {
            const PeerInfo& other = entry.second;
            if (entry.first == link.get() || other.code.empty() || m_sessions[other.code] != session)
                continue;
            if (!other.presence.empty())
                link->send(Link::Lane::Chat, other.presence);
            if (!other.call.empty())
                link->send(Link::Lane::Chat, other.call);
        }
    }
    if (wasKnocking && m_knocksChanged)
        m_knocksChanged();
}

std::vector<SignalingServer::KnockInfo> SignalingServer::knocks() const {
    std::vector<std::pair<double, KnockInfo>> waiting;
    for (const auto& entry : m_peers) {
        if (entry.second.knocking)
            waiting.push_back({entry.second.sinceMs, {entry.second.pid, entry.second.name}});
    }
    std::sort(waiting.begin(), waiting.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<KnockInfo> out;
    for (auto& entry : waiting)
        out.push_back(std::move(entry.second));
    return out;
}

void SignalingServer::answerKnock(const std::string& pid, bool allow) {
    for (auto& entry : m_peers) {
        PeerInfo& peer = entry.second;
        if (!peer.knocking || peer.pid != pid)
            continue;
        const auto link = peer.link;
        if (allow && !m_sessions.empty()) {
            const std::string code = m_sessions.begin()->second->codes.front();
            // So that they can come back by themselves after a drop.
            link->send(Link::Lane::Control, DumpJson({{"type", "let_in"}, {"code", code}}));
            admit(link, codeKey(code), "guest");
        } else {
            refuse(link, "declined");
            onLinkClosed(link.get(), "declined");
            link->close();
        }
        return;
    }
}

void SignalingServer::removePeer(const std::string& pid) {
    for (const auto& entry : m_sessions) {
        const auto session = entry.second;
        const size_t before = session->away.size();
        std::erase_if(session->away, [&](const Away& a) { return a.pid == pid; });
        for (const auto& guest : session->guests) {
            const auto peer = m_peers.find(guest.get());
            if (peer == m_peers.end() || peer->second.pid != pid)
                continue;
            const auto link = guest;
            session->banned.insert(pid);
            refuse(link, "removed");
            onLinkClosed(link.get(), "removed");
            link->close();
            return;
        }
        if (session->away.size() != before) {
            session->banned.insert(pid);
            sendPeerUpdate(session);
            return;
        }
    }
}

void SignalingServer::setGuestControl(bool allowed) {
    if (m_guestControl == allowed)
        return;
    m_guestControl = allowed;
    std::unordered_set<Session*> done;
    for (const auto& entry : m_sessions) {
        if (done.insert(entry.second.get()).second)
            sendPeerUpdate(entry.second);
    }
}

void SignalingServer::broadcast(const Session& session, const Link* except, Link::Lane lane,
                                const std::string& payload, bool v2Only) {
    const auto send = [&](const std::shared_ptr<Link>& link) {
        if (!link || link.get() == except)
            return;
        if (v2Only) {
            const auto peer = m_peers.find(link.get());
            if (peer == m_peers.end() || !peer->second.v2)
                return;
        }
        if (lane == Link::Lane::Share)
            queueShare(link, payload);
        else
            link->send(lane, payload);
    };
    send(session.host);
    for (const auto& guest : session.guests)
        send(guest);
}

void SignalingServer::queueShare(const std::shared_ptr<Link>& link, const std::string& payload) {
    // Senders that ignore share_flow: give up on this peer's copy rather than
    // run out of memory. It sees the gap and reports a failed transfer.
    const size_t before = link->queuedBytes(Link::Lane::Share);
    if (before > 32 * 1024 * 1024 || shareBacklogBytes(true) > 128 * 1024 * 1024)
        return;
    link->send(Link::Lane::Share, payload);
    if (const auto peer = m_peers.find(link.get()); peer != m_peers.end())
        peer->second.shareGiven += payload.size();
}

void SignalingServer::setSharePaused(PeerInfo& sender, bool paused) {
    if (sender.sharePaused == paused)
        return;
    sender.sharePaused = paused;
    sender.link->send(Link::Lane::Control, DumpJson({{"type", "share_flow"}, {"paused", paused}}));
}

size_t SignalingServer::shareBacklogBytes(bool all) const {
    size_t worst = 0, sum = 0;
    for (const auto& entry : m_peers) {
        const size_t queued = entry.second.link->queuedBytes(Link::Lane::Share);
        worst = std::max(worst, queued);
        sum += queued;
    }
    return all ? sum : worst;
}

void SignalingServer::handleMessage(const std::shared_ptr<Link>& link, json& j) {
    const std::string type = j.value("type", "");
    if (type == "join") {
        handleJoin(link, j);
        return;
    }

    const auto peerIt = m_peers.find(link.get());
    if (peerIt == m_peers.end())
        return;
    PeerInfo& info = peerIt->second;
    if (type == "leave") { // on purpose, so not "away"
        link->close();
        info.v2 = false;
        onLinkClosed(link.get(), "left");
        return;
    }
    const auto found = m_sessions.find(info.code);
    if (info.code.empty() || found == m_sessions.end() || !found->second)
        return;
    const auto session = found->second;
    const double now = SteadyNowMs();
    const bool fromHost = info.role == "host";
    j["code"] = info.code;
    j["pid"] = info.pid; // never what the sender claims

    if (type == "share_meta" || type == "share_chunk" || type == "share_done") {
        if (type == "share_meta" && !info.shareRate.allow(now, 1.0, 30.0))
            return;
        broadcast(*session, link.get(), Link::Lane::Share, DumpJson(j));
        // A guest on a fast link would otherwise pile its whole file up in our
        // memory for a guest on a slow one. (Our own host client asks directly.)
        if (!fromHost && shareBacklogBytes() > 4 * 1024 * 1024)
            setSharePaused(info, true);
        return;
    }

    if (type == "intent") {
        if (fromHost) {
            LogWarn("signaling") << "Intent rejected; only guests can send intents" << std::endl;
            return;
        }
        const std::string intent = DumpJson(j);
        if (session->host && intent.size() <= 4096 && info.controlRate.allow(now, 20.0, 60.0))
            session->host->send(Link::Lane::Control, intent);
        return;
    }

    if (type == "state" || type == "file" || type == "open_url") {
        if (!fromHost) {
            LogWarn("signaling") << "Rejected; only the host can send " << type << std::endl;
            return;
        }
        // "The host closed the film": 1.x peers do not know that one.
        const bool noFilm = type == "file" && JsonValue(j, "size", 0LL) <= 0;
        broadcast(*session, link.get(), Link::Lane::Control, DumpJson(j), noFilm);
        return;
    }

    if (type == "chat" || type == "reaction" || type == "buffering") {
        // Generous: messages written while offline arrive all at once.
        if (!info.chatRate.allow(now, 10.0, 200.0))
            return;
        if (type == "chat" && j.contains("text")) {
            const std::string message = j["text"].get<std::string>();
            if (message.size() > kMaxChatBytes)
                j["text"] = text(j, "text", kMaxChatBytes);
        }
        // A picture without words: to 1.x peers it is just the file that comes with it.
        const bool onlyPicture = type == "chat" && j.contains("image") &&
                                 JsonValue(j, "text", std::string()).empty();
        const std::string said = DumpJson(j);
        if (said.size() <= 64 * 1024)
            broadcast(*session, link.get(), Link::Lane::Chat, said, onlyPicture);
        return;
    }

    if (type == "relay_voice_start" || type == "relay_voice_stop" || type == "relay_voice_frame") {
        // 1.x calls are between two people.
        if (session->guests.size() > 1)
            return;
        const std::shared_ptr<Link> target =
            !fromHost ? session->host
                      : session->guests.empty() ? nullptr : session->guests.front();
        if (target)
            target->send(type == "relay_voice_frame" ? Link::Lane::Voice : Link::Lane::Control,
                         DumpJson(j));
        return;
    }

    if (info.v2)
        relayV2(info, session, type, j);
}

// Messages only 2.x peers send and get. Rebuilt field by field, so nothing unknown passes.
void SignalingServer::relayV2(PeerInfo& from, const std::shared_ptr<Session>& session,
                              const std::string& type, const json& j) {
    const double now = SteadyNowMs();
    json out{{"type", type}, {"code", from.code}, {"pid", from.pid}};
    Link::Lane lane = Link::Lane::Chat;
    if (type == "countdown") {
        if (from.role != "host")
            return;
        out["at"] = number(j, "at", 0.0);
        out["from"] = number(j, "from", 0.0);
        lane = Link::Lane::Control;
    } else if (type == "chat_react" || type == "typing" || type == "seen") {
        if (!from.chatRate.allow(now, 10.0, 200.0))
            return;
        if (type != "typing") {
            out["id"] = text(j, "id", 64);
            if (out["id"].get<std::string>().empty())
                return;
        }
        if (type != "seen")
            out["on"] = JsonValue(j, "on", false);
        if (type == "chat_react") {
            const std::string emoji = JsonValue(j, "emoji", std::string());
            if (emoji.empty() || emoji.size() > 32)
                return;
            out["emoji"] = emoji;
        }
    } else if (type == "presence" || type == "call") {
        if (!from.presenceRate.allow(now, 5.0, 40.0))
            return;
        if (type == "presence") {
            out["ready"] = JsonValue(j, "ready", false);
            out["file"] = text(j, "file", 16);
            out["time"] = number(j, "time", -1.0);
            out["ping"] = std::clamp(number(j, "ping", -1.0), -1.0, 60000.0);
        } else {
            out["on"] = JsonValue(j, "on", false);
        }
        const bool inCall = JsonValue(j, type == "call" ? "on" : "call", false);
        const bool muted = JsonValue(j, "muted", false);
        if (type == "presence")
            out["call"] = inCall;
        out["muted"] = muted;
        const bool changed = inCall != from.inCall;
        from.inCall = inCall;
        from.muted = muted;
        (type == "call" ? from.call : from.presence) = DumpJson(out);
        if (changed)
            updateFast();
    } else {
        LogDebug("signaling") << "Message ignored " << type << std::endl;
        return;
    }
    broadcast(*session, from.link.get(), lane, DumpJson(out), true);
}

std::string SignalingServer::generateCode() const {
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    static constexpr int alphabet_len = static_cast<int>(sizeof(alphabet) - 1);
    std::random_device rng; // the code is the only access control: not predictable
    std::uniform_int_distribution<int> dist(0, alphabet_len - 1);
    std::string code;
    code.reserve(8);
    for (int i = 0; i < 8; ++i) {
        int idx = dist(rng);
        code.push_back(alphabet[idx]);
    }
    return code;
}

void SignalingServer::sendPeerUpdate(const std::shared_ptr<Session>& session) {
    if (!session)
        return;
    const auto infoOf = [this](const std::shared_ptr<Link>& link) -> const PeerInfo* {
        const auto it = link ? m_peers.find(link.get()) : m_peers.end();
        return it == m_peers.end() ? nullptr : &it->second;
    };
    // Roster: peers are announced by name rather than as "Guest". Nameless
    // entries are peers from before `join` carried a nickname.
    json names = json::array();
    json roster = json::array();
    const auto add = [&](const PeerInfo* peer, bool host) {
        if (peer)
            roster.push_back({{"pid", peer->pid}, {"name", peer->name}, {"host", host},
                              {"v2", peer->v2}, {"away", false}});
    };
    const PeerInfo* host = infoOf(session->host);
    add(host, true);
    for (const auto& guest : session->guests) {
        const PeerInfo* peer = infoOf(guest);
        names.push_back(peer ? peer->name : std::string());
        add(peer, false);
    }
    for (const Away& away : session->away)
        roster.push_back({{"pid", away.pid}, {"name", away.name}, {"host", false},
                          {"v2", true}, {"away", true}});

    json payload{{"type", "peer_update"},
                 {"host", session->host != nullptr},
                 {"guests", static_cast<int>(session->guests.size())},
                 {"names", names},
                 {"hostName", host ? host->name : std::string()}};
    const std::string plain = DumpJson(payload);
    payload["roster"] = roster;
    payload["hostPid"] = host ? host->pid : std::string();
    payload["guestControl"] = m_guestControl;
    const auto send = [&](const std::shared_ptr<Link>& link) {
        const PeerInfo* peer = infoOf(link);
        if (!peer)
            return;
        if (peer->v2) {
            payload["you"] = peer->pid;
            link->send(Link::Lane::Control, DumpJson(payload));
        } else {
            link->send(Link::Lane::Control, plain);
        }
    };
    send(session->host);
    for (const auto& guest : session->guests)
        send(guest);
}
