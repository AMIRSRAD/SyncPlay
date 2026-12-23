#include "signaling_server.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <random>
#include <unordered_set>

#include "../core/json_utils.h"
#include "../core/logging.h"
#include "../core/string_utils.h"
#include "../core/utf.h"
#include "safe_send.h"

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
#if defined(_WIN32) && !defined(SYNCPLAY_TESTING)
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

std::string normalizeMode(const std::string& mode) {
    const std::string value = ToLower(Trim(mode));
    (void)value;
    return "relay";
}
}

SignalingServer::SignalingServer() = default;

SignalingServer::~SignalingServer() {
    stop();
}

namespace {
// Codes and passwords ignore case: join boxes only type capitals.
std::string codeKey(const std::string& code) {
    return ToLower(Trim(code));
}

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
#ifdef SYNCPLAY_TESTING
    const std::string bindForLog = "127.0.0.1"; // tests: no firewall prompt
#else
    const std::string bindForLog = "0.0.0.0";
#endif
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
        m_events.push([this, socket]() { onClientConnected(socket); });
    });
    LogInfo("signaling") << "Signaling server started on "
                          << (bindAddress.empty() ? std::string("0.0.0.0") : bindAddress)
                          << " port " << m_port << std::endl;
    return m_port > 0;
}

void SignalingServer::stop() {
    if (!m_server)
        return;
    LogInfo("signaling") << "Stopping signaling server port " << m_port << std::endl;
    m_peers.clear();
    m_sessions.clear();
    m_wrongCodes.clear();
    m_server->stop();
    m_server.reset();
    m_port = 0;
    m_events.clear();
}

std::string SignalingServer::createSession() {
    std::string code;
    do {
        code = generateCode();
    } while (m_sessions.find(codeKey(code)) != m_sessions.end());

    auto session = std::make_shared<Session>();
    session->codes.push_back(code);
    session->mode = "relay";
    static const char hex[] = "0123456789abcdef";
    std::random_device rng;
    for (int i = 0; i < 32; ++i)
        session->hostKey.push_back(hex[rng() & 15u]);
    m_sessions[codeKey(code)] = session;
    return code;
}

std::string SignalingServer::hostKey(const std::string& code) const {
    const auto it = m_sessions.find(codeKey(code));
    return it == m_sessions.end() || !it->second ? std::string() : it->second->hostKey;
}

bool SignalingServer::addAlias(const std::string& alias, const std::string& targetCode) {
    const std::string trimmed = codeKey(alias);
    if (trimmed.empty())
        return false;
    auto targetIt = m_sessions.find(codeKey(targetCode));
    if (targetIt == m_sessions.end())
        return false;

    auto target = targetIt->second;
    auto existing = m_sessions.find(trimmed);
    if (existing != m_sessions.end())
        return existing->second == target;

    target->codes.push_back(trimmed);
    m_sessions[trimmed] = target;
    return true;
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

void SignalingServer::pumpEvents() {
    m_events.drain();
    flushShareQueues();
}

bool SignalingServer::guessingBlocked(const std::string& address) {
    const auto it = m_wrongCodes.find(address);
    if (it == m_wrongCodes.end())
        return false;
    if (std::chrono::steady_clock::now() - it->second.last > kWrongCodeWindow) {
        m_wrongCodes.erase(it);
        return false;
    }
    return it->second.count >= kMaxWrongCodes;
}

void SignalingServer::recordWrongCode(const std::string& address) {
    const auto now = std::chrono::steady_clock::now();
    if (m_wrongCodes.size() > 1024)
        std::erase_if(m_wrongCodes, [&](const auto& entry) {
            return now - entry.second.last > kWrongCodeWindow;
        });
    WrongCodes& record = m_wrongCodes[address];
    ++record.count;
    record.last = now;
}

void SignalingServer::queueShare(rtc::WebSocket* socket, const std::string& payload) {
    const auto it = m_peers.find(socket);
    if (it == m_peers.end())
        return;
    // Senders that ignore share_flow: give up on this peer's copy rather than
    // run out of memory. It sees the gap and reports a failed transfer.
    if (it->second.shareQueuedBytes > 256 * 1024 * 1024)
        return;
    it->second.shareQueue.push_back(payload);
    it->second.shareQueuedBytes += payload.size();
}

void SignalingServer::flushShareQueues() {
    // Small enough that a state message waits a fraction of a second at worst
    // on a slow uplink; refilled every frame, so a LAN still runs at full speed.
    constexpr size_t kMaxInFlight = 64 * 1024;
    constexpr size_t kMaxPerPump = 1024 * 1024;
    for (auto& entry : m_peers) {
        PeerInfo& peer = entry.second;
        size_t sent = 0;
        while (!peer.shareQueue.empty() && peer.socket && peer.socket->isOpen() &&
               sent < kMaxPerPump && peer.socket->bufferedAmount() < kMaxInFlight) {
            const std::string payload = std::move(peer.shareQueue.front());
            peer.shareQueue.pop_front();
            peer.shareQueuedBytes -= payload.size();
            sent += payload.size();
            SafeSend(peer.socket, payload);
        }
    }
    if (shareBacklogBytes() < 1024 * 1024) {
        for (auto& entry : m_peers) {
            if (entry.second.sharePaused)
                setSharePaused(entry.second, false);
        }
    }
}

void SignalingServer::setSharePaused(PeerInfo& sender, bool paused) {
    if (sender.sharePaused == paused)
        return;
    sender.sharePaused = paused;
    SafeSend(sender.socket, DumpJson({{"type", "share_flow"}, {"paused", paused}}));
}

size_t SignalingServer::shareBacklogBytes() const {
    size_t worst = 0;
    for (const auto& entry : m_peers)
        worst = std::max(worst, entry.second.shareQueuedBytes);
    return worst;
}

void SignalingServer::onClientConnected(const std::shared_ptr<rtc::WebSocket>& socket) {
    if (!socket)
        return;
    rtc::WebSocket* raw = socket.get();
    PeerInfo peer;
    peer.socket = socket;
    m_peers[raw] = std::move(peer);
    LogInfo("signaling") << "Client connected " << raw << std::endl;

    socket->onMessage({}, [this, raw](rtc::string text) {
        if (text.empty())
            return;
        const std::string payload = text;
        m_events.push([this, raw, payload]() { onTextMessage(raw, payload); });
    });

    socket->onClosed([this, raw]() {
        m_events.push([this, raw]() { onSocketDisconnected(raw); });
    });

    socket->onError([this, raw](std::string) {
        m_events.push([this, raw]() { onSocketDisconnected(raw); });
    });
}

void SignalingServer::onSocketDisconnected(rtc::WebSocket* socket) {
    if (!socket)
        return;
    LogInfo("signaling") << "Client disconnected " << socket << std::endl;

    auto peerIt = m_peers.find(socket);
    if (peerIt == m_peers.end())
        return;
    const std::string code = peerIt->second.code;
    m_peers.erase(peerIt);
    leaveSession(socket, code);
}

void SignalingServer::leaveSession(rtc::WebSocket* socket, const std::string& code) {
    if (code.empty())
        return;

    auto sessionIt = m_sessions.find(code);
    if (sessionIt == m_sessions.end())
        return;
    auto session = sessionIt->second;
    if (!session)
        return;

    if (session->host && session->host.get() == socket) {
        session->host.reset();
    }

    session->guests.erase(std::remove_if(session->guests.begin(), session->guests.end(),
                                         [socket](const std::shared_ptr<rtc::WebSocket>& guest) {
                                             return guest && guest.get() == socket;
                                         }), session->guests.end());

    // An empty session is kept: unknown codes are rejected, so dropping it would
    // lock the host out after a brief disconnect. stop() clears everything.
    sendPeerUpdate(session);
}

void SignalingServer::onTextMessage(rtc::WebSocket* socket, const std::string& message) {
    // Anything that can reach the port can send anything. A field of the wrong
    // type makes the JSON accessors throw; drop the message, never the app.
    try {
        handleTextMessage(socket, message);
    } catch (const std::exception& e) {
        LogWarn("signaling") << "Dropped malformed message: " << e.what() << std::endl;
    }
}

void SignalingServer::handleTextMessage(rtc::WebSocket* socket, const std::string& message) {
    if (!socket)
        return;

    auto j = nlohmann::json::parse(message, nullptr, false);
    if (!j.is_object())
        return;

    std::string type = j.value("type", "");
    if (type == "ping") {
        // RTT probe: echo straight back to the sender with its timestamp intact.
        // Works pre-join too, so latency is known before the first state message.
        auto pingPeer = m_peers.find(socket);
        if (pingPeer != m_peers.end() && pingPeer->second.socket) {
            j["type"] = "pong";
            SafeSend(pingPeer->second.socket, DumpJson(j));
        }
        return;
    }
    if (type == "join") {
        std::string code = codeKey(j.value("code", std::string()));
        std::string role = ToLower(Trim(j.value("role", std::string())));
        std::string mode = normalizeMode(j.value("mode", std::string("relay")));
        std::string name = Trim(j.value("name", std::string()));
        TruncateUtf8(name, 64);
        LogInfo("signaling") << "Join request role " << role
                             << " code " << code
                             << " mode " << mode
                             << " socket " << socket << std::endl;
        if (code.empty() || (role != "host" && role != "guest")) {
            LogWarn("signaling") << "Join rejected; invalid code/role " << role << " " << code << std::endl;
            return;
        }

        const auto joining = m_peers.find(socket);
        if (joining == m_peers.end())
            return;
        const auto reject = [&](const char* reason) {
            LogWarn("signaling") << "Join rejected; " << reason << std::endl;
            SafeSend(joining->second.socket, DumpJson({{"type", "join_error"}, {"reason", reason}}));
        };
        // "address:port"; the port differs per connection.
        std::string address = joining->second.socket->remoteAddress().value_or(std::string());
        address = address.substr(0, address.rfind(':'));
        const auto isHostKey = [&](const std::string& wanted) {
            return role == "host" && !hostKey(wanted).empty() &&
                   j.value("hostKey", std::string()) == hostKey(wanted);
        };
        // Refused even with the right code, or a guesser would still learn it.
        // Someone already inside (renaming, reconnecting) is not guessing.
        if (joining->second.code.empty() && guessingBlocked(address) && !isHostKey(code)) {
            reject("too_many_attempts");
            return;
        }
        const auto found = m_sessions.find(code);
        if (found == m_sessions.end() || !found->second) {
            recordWrongCode(address);
            reject("unknown_code");
            return;
        }
        if (role == "host" && j.value("hostKey", std::string()) != found->second->hostKey) {
            reject("not_host");
            return;
        }
        // Moving to another session (or role) leaves the previous one first.
        const std::string prevCode = joining->second.code;
        const auto prev = m_sessions.find(prevCode);
        if (prev != m_sessions.end() &&
            (prev->second != found->second || joining->second.role != role))
            leaveSession(socket, prevCode);

        auto session = m_sessions[code];
        if (!session)
            return;
        if (session->mode.empty())
            session->mode = mode;
        if (session->mode != mode) {
            LogWarn("signaling") << "Join rejected; mode mismatch " << mode << " expected "
                                 << session->mode << std::endl;
            auto peerIt = m_peers.find(socket);
            if (peerIt != m_peers.end() && peerIt->second.socket)
                peerIt->second.socket->close();
            return;
        }

        if (role == "host") {
            if (session->host && session->host.get() != socket)
                session->host->close();
            session->host = m_peers[socket].socket;
        } else {
            bool exists = false;
            for (const auto& guest : session->guests) {
                if (guest.get() == socket) {
                    exists = true;
                    break;
                }
            }
            if (!exists)
                session->guests.push_back(m_peers[socket].socket);
        }

        PeerInfo& info = m_peers[socket];
        info.code = code;
        info.role = role;
        info.name = name;
        LogInfo("signaling") << "Join " << role << " " << code << " mode " << session->mode << std::endl;
        sendPeerUpdate(session);
        return;
    }

    auto peerIt = m_peers.find(socket);
    if (peerIt == m_peers.end())
        return;

    struct { std::string code, role; } const info{peerIt->second.code, peerIt->second.role};
    if (m_sessions.find(info.code) == m_sessions.end())
        return;

    auto session = m_sessions[info.code];
    if (!session)
        return;

    if (type == "share_meta" || type == "share_chunk" || type == "share_done") {
        if (session->mode != "relay")
            return;
        j["code"] = info.code;
        std::string payload = DumpJson(j);
        if (info.role == "host") {
            for (const auto& guest : session->guests) {
                if (guest)
                    queueShare(guest.get(), payload);
            }
        } else {
            if (session->host)
                queueShare(session->host.get(), payload);
            for (const auto& guest : session->guests) {
                if (guest && guest.get() != socket)
                    queueShare(guest.get(), payload);
            }
        }
        // A guest on a fast link would otherwise pile its whole file up in our
        // memory for a guest on a slow one. (Our own host client asks directly.)
        if (info.role == "guest" && shareBacklogBytes() > 4 * 1024 * 1024)
            setSharePaused(peerIt->second, true);
        if (type != "share_chunk")
            LogInfo("signaling") << "Relay " << type << " for " << info.code << " from "
                                 << info.role << std::endl;
        return;
    }

    if (type == "intent") {
        if (session->mode != "relay") {
            LogWarn("signaling") << "Intent ignored outside relay session " << info.code << std::endl;
            return;
        }
        if (info.role != "guest") {
            LogWarn("signaling") << "Intent rejected; only guests can send intents" << std::endl;
            return;
        }
        j["code"] = info.code;
        std::string payload = DumpJson(j);
        if (session->host)
            SafeSend(session->host, payload);
        LogInfo("signaling") << "Relay intent for " << info.code << " from guest" << std::endl;
        return;
    }

    if (type == "state" || type == "file" || type == "chat" || type == "reaction" ||
        type == "buffering" || type == "open_url") {
        if (session->mode != "relay") {
            LogWarn("signaling") << "Relay message ignored outside relay session " << type << std::endl;
            return;
        }
        if ((type == "state" || type == "file" || type == "open_url") && info.role != "host") {
            LogWarn("signaling") << "Relay message rejected; only host can send " << type << std::endl;
            return;
        }
        j["code"] = info.code;
        std::string payload = DumpJson(j);
        if (type == "chat" || type == "state" || type == "reaction" ||
            type == "buffering") {
            if (info.role == "host") {
                for (const auto& guest : session->guests) {
                    if (guest)
                        SafeSend(guest, payload);
                }
            } else {
                if (session->host)
                    SafeSend(session->host, payload);
                for (const auto& guest : session->guests) {
                    if (guest && guest.get() != socket)
                        SafeSend(guest, payload);
                }
            }
        } else {
            for (const auto& guest : session->guests) {
                if (guest)
                    SafeSend(guest, payload);
            }
        }
        LogInfo("signaling") << "Relay " << type << " for " << info.code
                             << " from " << info.role << std::endl;
        return;
    }

    if (type == "relay_voice_start" || type == "relay_voice_stop" || type == "relay_voice_frame") {
        if (session->mode != "relay") {
            LogWarn("signaling") << "Relay voice ignored outside relay session " << info.code << std::endl;
            return;
        }
        if (session->guests.size() > 1) {
            LogWarn("signaling") << "Relay voice rejected; multiple guests in session "
                                 << info.code << std::endl;
            return;
        }

        std::shared_ptr<rtc::WebSocket> target;
        if (info.role == "host") {
            if (!session->guests.empty())
                target = session->guests.front();
        } else {
            target = session->host;
        }
        if (!target)
            return;

        j["code"] = info.code;
        const std::string payload = DumpJson(j);
        SafeSend(target, payload);
        if (type != "relay_voice_frame") {
            LogInfo("signaling") << "Relay " << type << " for " << info.code << std::endl;
        }
        return;
    }
    LogWarn("signaling") << "Message ignored in relay session " << type << std::endl;
}

std::string SignalingServer::generateCode() const {
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    static constexpr int alphabet_len = static_cast<int>(sizeof(alphabet) - 1);
    std::random_device rng; // the code is the only access control: not predictable
    std::uniform_int_distribution<int> dist(0, alphabet_len - 1);
    std::string code;
    code.reserve(6);
    for (int i = 0; i < 6; ++i) {
        int idx = dist(rng);
        code.push_back(alphabet[idx]);
    }
    return code;
}

std::string SignalingServer::resolveLocalAddress() const {
    return resolveLocalIPv4();
}

void SignalingServer::sendPeerUpdate(const std::shared_ptr<Session>& session) {
    if (!session)
        return;
    const int guestCount = static_cast<int>(session->guests.size());
    // Roster: peers are announced by name rather than as "Guest". Nameless
    // entries are peers from before `join` carried a nickname.
    const auto nameOf = [this](const std::shared_ptr<rtc::WebSocket>& sock) {
        if (!sock)
            return std::string();
        const auto it = m_peers.find(sock.get());
        return it == m_peers.end() ? std::string() : it->second.name;
    };
    nlohmann::json guestNames = nlohmann::json::array();
    for (const auto& guest : session->guests)
        guestNames.push_back(nameOf(guest));
    const std::string hostName = nameOf(session->host);

    nlohmann::json hostPayload{
            {"type", "peer_update"},
            {"host", true},
            {"guests", guestCount},
            {"names", guestNames},
            {"hostName", hostName}
    };
    if (session->host)
        SafeSend(session->host, DumpJson(hostPayload));

    nlohmann::json guestPayload{
            {"type", "peer_update"},
            {"host", session->host != nullptr},
            {"guests", guestCount},
            {"names", guestNames},
            {"hostName", hostName}
    };
    const std::string payload = DumpJson(guestPayload);
    for (const auto& guest : session->guests) {
        if (guest)
            SafeSend(guest, payload);
    }
}
