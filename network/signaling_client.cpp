#include "signaling_client.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "../core/base64.h"
#include "../core/json_utils.h"
#include "../core/logging.h"
#include "../core/string_utils.h"
#include "room_code.h"

namespace {
constexpr double kInternetDelayMs = 600.0;  // the meeting servers are not bothered when the
                                            // host is on the same network
constexpr double kJoinTimeoutMs = 10000.0;
constexpr int kJoinTries = 6; // about half a minute with the growing pauses
constexpr double kPingMs = 2000.0;
constexpr double kSilentMs = 8000.0;        // a 2.x host answers pings whatever it is doing
constexpr double kSilentOldMs = 30000.0;    // a 1.x one stops while a file dialog is open
constexpr double kCheckMs = 2500.0;
constexpr size_t kMaxPending = 1000;
constexpr size_t kMaxPendingBytes = 4 * 1024 * 1024;

bool normalize_ws_url(const std::string& input, std::string& out) {
    std::string trimmed = Trim(input);
    if (trimmed.empty())
        return false;
    if (trimmed.find("://") == std::string::npos)
        trimmed = "ws://" + trimmed;

    const size_t scheme_end = trimmed.find("://");
    if (scheme_end == std::string::npos)
        return false;
    const size_t host_start = scheme_end + 3;
    if (host_start >= trimmed.size())
        return false;
    const size_t host_end = trimmed.find('/', host_start);
    const std::string host = trimmed.substr(host_start, host_end - host_start);
    if (host.empty())
        return false;
    out = trimmed;
    return true;
}

// Which failure to tell when every road failed: the one that says most.
int weight(const std::string& reason) {
    if (reason.empty() || reason == "unreachable")
        return 0;
    if (reason == "no_board" || reason == "no_host" || reason == "blocked" || reason == "no_answer")
        return 1;
    if (reason == "bad_address")
        return 2;
    if (reason == "unknown_code")
        return 4;
    if (reason == "not_v2" || reason == "tampered" || reason == "bad_message")
        return 3;
    return 5; // "too_many_attempts", "removed", "declined", "newer_version", "room_full", ...
}

// The right host has spoken.
bool isDecision(const std::string& reason) {
    return reason == "removed" || reason == "declined" || reason == "room_full" || reason == "closed";
}

// Trying again cannot help with these.
bool isFinal(const std::string& reason) {
    return weight(reason) >= 4;
}
}

SignalingClient::SignalingClient() {
    setConnectionState("Idle");
}

SignalingClient::~SignalingClient() {
    clearAttempts();
}

void SignalingClient::connectToServer(const std::string& url) {
    connectByRoads({{"", url, false}}, {});
}

void SignalingClient::connectByRoads(std::vector<Road> roads, const std::string& secret) {
    m_roads = std::move(roads);
    m_secret = NormalizeRoomCode(secret);
    m_reconnectPending = false;
    startAttempts();
}

void SignalingClient::startAttempts() {
    clearAttempts();
    m_joined = false;
    m_waitingAtDoor = false;
    m_sharePaused = false;
    m_hostIsV2 = false;
    m_checkStartMs = 0.0;
    m_failReason.clear();
    m_clock->reset();
    bool local = false;
    for (const Road& road : m_roads)
        local = local || road.kind != "internet";
    for (const Road& road : m_roads)
        addAttempt(road, road.kind == "internet" && local ? kInternetDelayMs : 0.0);
    // Starting one may fail at once and remove it.
    std::vector<uint64_t> ids;
    for (const auto& attempt : m_attempts)
        ids.push_back(attempt->id);
    setConnectionState(m_autoRejoin ? "Reconnecting" : "Connecting");
    for (const uint64_t id : ids) {
        const auto it = std::find_if(m_attempts.begin(), m_attempts.end(),
                                     [&](const auto& a) { return a->id == id; });
        if (it != m_attempts.end() && (*it)->startAtMs <= SteadyNowMs())
            startAttempt(**it);
    }
    if (m_roads.empty()) {
        m_failReason = "bad_address";
        roundFailed();
    }
}

void SignalingClient::addAttempt(const Road& road, double delayMs) {
    auto attempt = std::make_unique<Attempt>();
    attempt->id = ++m_nextAttempt;
    attempt->road = road;
    attempt->startAtMs = SteadyNowMs() + delayMs;
    m_attempts.push_back(std::move(attempt));
}

void SignalingClient::addRoad(const Road& road) {
    const bool known = std::any_of(m_roads.begin(), m_roads.end(), [&](const Road& r) {
        return r.kind == road.kind && r.url == road.url;
    });
    if (known || m_roads.size() >= 12)
        return;
    m_roads.push_back(road);
    if (!m_joined && !m_attempts.empty())
        addAttempt(road, 0.0);
}

void SignalingClient::startAttempt(Attempt& attempt) {
    const uint64_t id = attempt.id;
    attempt.started = true;
    if (attempt.road.kind == "internet") {
        LogInfo("signaling") << "Looking for the host over the internet" << std::endl;
        attempt.dialer = std::make_unique<P2pGuest>(m_secret, m_p2pOptions);
        attempt.dialer->onOpen([this, id](std::shared_ptr<rtc::PeerConnection> peer,
                                          std::shared_ptr<rtc::DataChannel> channel) {
            m_events.push([this, id, peer = std::move(peer), channel = std::move(channel)]() {
                const auto link = std::make_shared<Link>(channel, peer);
                startLink(id, link);
                link->checkClosed();
            });
        });
        attempt.dialer->onFailed([this, id](std::string reason) {
            m_events.push([this, id, reason]() { onLost(id, reason); });
        });
        attempt.dialer->start();
        return;
    }

    std::string wsUrl;
    if (!normalize_ws_url(attempt.road.url, wsUrl)) {
        onLost(id, "bad_address");
        return;
    }
    LogInfo("signaling") << "Connecting to " << wsUrl << std::endl;
    rtc::WebSocket::Configuration config;
    if (!m_proxyUrl.empty() && !IsLocalUrl(wsUrl)) {
        try {
            config.proxyServer = rtc::ProxyServer(m_proxyUrl);
        } catch (const std::exception& e) {
            LogWarn("signaling") << "Invalid proxy " << m_proxyUrl << ": " << e.what() << std::endl;
        }
    }
    config.connectionTimeout = std::chrono::seconds(12);
    // The library throws on addresses it cannot parse ("ws://host:abc").
    try {
        const auto socket = std::make_shared<rtc::WebSocket>(config);
        const auto link = std::make_shared<Link>(socket);
        if (!attempt.road.kind.empty())
            link->secureAsGuest(m_secret, attempt.road.requireV2);
        startLink(id, link);
        socket->open(wsUrl);
    } catch (const std::exception& e) {
        LogWarn("signaling") << "Cannot open " << wsUrl << ": " << e.what() << std::endl;
        onLost(id, "bad_address");
    }
}

void SignalingClient::startLink(uint64_t id, const std::shared_ptr<Link>& link) {
    const auto it = std::find_if(m_attempts.begin(), m_attempts.end(),
                                 [&](const auto& a) { return a->id == id; });
    if (it == m_attempts.end())
        return; // another road won meanwhile
    (*it)->link = link;
    Link::Handlers handlers;
    handlers.ready = [this, id]() { m_events.push([this, id]() { onReady(id); }); };
    handlers.closed = [this, id](std::string reason) {
        m_events.push([this, id, reason]() { onLost(id, reason); });
    };
    handlers.text = [this, id, clock = m_clock](std::string payload) {
        const double now = SteadyNowMs();
        const auto message = std::make_shared<nlohmann::json>(
            nlohmann::json::parse(payload, nullptr, false));
        if (!message->is_object())
            return;
        const std::string type = JsonValue(*message, "type", std::string());
        if (type == "pong") { // here, not in the queue: waiting would count as distance
            const double sent = JsonValue(*message, "t", 0.0);
            if (sent <= 0.0)
                return;
            if (message->contains("st"))
                clock->add(sent, now, JsonValue(*message, "st", std::nan("")));
            else
                clock->addRtt(now - sent);
            return;
        }
        m_events.push([this, id, type, message]() { onText(id, type, *message); });
    };
    handlers.binary = [this, id, sink = m_dataSink](std::vector<uint8_t> data) {
        if (data[0] == 'D') {
            if (sink)
                sink(data);
        } else if (data[0] == 'V' && data.size() > 11 && data.size() <= 1500) {
            const auto frame = std::make_shared<std::vector<uint8_t>>(std::move(data));
            m_events.push([this, id, frame]() {
                if (id == m_current && m_joined && m_voiceCb)
                    m_voiceCb(*frame);
            });
        }
    };
    link->start(std::move(handlers));
}

void SignalingClient::clearAttempts(uint64_t except) {
    std::vector<std::unique_ptr<Attempt>> old;
    for (auto& attempt : m_attempts) {
        if (attempt->id != except)
            old.push_back(std::move(attempt));
    }
    std::erase(m_attempts, nullptr);
    if (m_current != except) {
        m_current = 0;
        m_link.reset();
    }
    for (const auto& attempt : old) {
        if (attempt->link) {
            attempt->link->detach();
            attempt->link->close();
        }
    }
}

void SignalingClient::onReady(uint64_t id) {
    for (const auto& attempt : m_attempts) {
        if (attempt->id == id)
            attempt->ready = true;
    }
    tryJoin();
}

void SignalingClient::tryJoin() {
    if (m_current != 0 || (m_sessionCode.empty() && !m_knock) || m_role.empty())
        return;
    for (const auto& attempt : m_attempts) {
        if (!attempt->ready || attempt->joinSent || !attempt->link)
            continue;
        attempt->joinSent = true;
        attempt->joinMs = SteadyNowMs();
        m_current = attempt->id;
        m_link = attempt->link;
        m_via = attempt->road.kind;
        LogInfo("signaling") << "Sending join as " << m_role << std::endl;
        sendJoin(m_link);
        return;
    }
}

bool SignalingClient::sendJoin(const std::shared_ptr<Link>& link) {
    nlohmann::json j;
    j["type"] = "join";
    j["code"] = m_sessionCode;
    j["role"] = m_role;
    j["mode"] = m_mode;
    j["name"] = m_displayName;
    if (!m_pid.empty()) {
        j["caps"] = {"v2"};
        j["pid"] = m_pid;
        // Proves the id is ours, so nobody else can take our place. Only over an encrypted
        // connection or within this PC: a listener must not learn it.
        if (link->encrypted() || !m_hostKey.empty())
            j["pidKey"] = m_pidKey;
    }
    if (m_knock)
        j["knock"] = true;
    if (m_role == "host" && !m_hostKey.empty())
        j["hostKey"] = m_hostKey;
    return link->send(Link::Lane::Control, DumpJson(j));
}

void SignalingClient::onJoined(uint64_t id) {
    m_joined = true;
    m_autoRejoin = true;
    m_joinTriesLeft = 0;
    m_waitingAtDoor = false;
    m_failReason.clear();
    m_reconnectBackoff = std::chrono::milliseconds(1000);
    clearAttempts(id); // the other roads
    for (const auto& attempt : m_attempts)
        attempt->dialer.reset(); // leaves the meeting servers; the connection itself lives on
    m_quickPings = 5;
    m_nextPingMs = 0.0;
    flushPending();
    setConnectionState("Connected");
}

void SignalingClient::onText(uint64_t id, const std::string& type, const nlohmann::json& message) {
    if (id != m_current)
        return;
    if (type == "join_error") {
        const std::string reason = JsonValue(message, "reason", std::string());
        if (reason != "waiting") {
            onJoinError(id, reason.empty() ? "refused" : reason);
        } else if (!m_waitingAtDoor && !m_joined) {
            m_waitingAtDoor = true;
            clearAttempts(id);
            if (m_connectionStateCb)
                m_connectionStateCb();
        }
        return;
    }
    if (type == "let_in") {
        // The room's code: we were let in without it, or it has changed. For reconnecting.
        std::string code = JsonValue(message, "code", std::string());
        if (LooksLikeRoomCode(NormalizeRoomCode(code))) {
            m_sessionCode = code;
            m_secret = NormalizeRoomCode(code);
            m_knock = false;
        }
        if (m_messageCb)
            m_messageCb(type, message);
        return;
    }
    if (!m_joined) {
        if (type == "share_flow")
            return;
        onJoined(id);
        if (id != m_current)
            return; // a callback left the session
    }
    dispatch(type, message);
}

void SignalingClient::onJoinError(uint64_t id, const std::string& reason) {
    LogWarn("signaling") << "Join refused: " << reason << std::endl;
    const auto it = std::find_if(m_attempts.begin(), m_attempts.end(),
                                 [&](const auto& a) { return a->id == id; });
    const bool guess = it != m_attempts.end() && (*it)->road.guess;
    if (m_joined || isDecision(reason) ||
        (isFinal(reason) && reason != "unknown_code" && !guess)) {
        m_joined = false;
        m_failReason = reason;
        clearAttempts();
        roundFailed();
        return;
    }
    // Perhaps another program answers at that address; the other roads may still be right.
    onLost(id, reason);
}

void SignalingClient::onLost(uint64_t id, const std::string& why) {
    const auto it = std::find_if(m_attempts.begin(), m_attempts.end(),
                                 [&](const auto& a) { return a->id == id; });
    if (it == m_attempts.end())
        return;
    // Proving the code during the handshake failed: the same as a wrong code later.
    std::string reason = why == "wrong_code" ? "unknown_code" : why.empty() ? "unreachable" : why;
    if ((*it)->road.guess && !isDecision(reason))
        reason = "unreachable"; // not our room, so it says nothing about ours
    if (weight(reason) >= weight(m_failReason))
        m_failReason = reason;
    const std::unique_ptr<Attempt> attempt = std::move(*it);
    m_attempts.erase(it);
    // The host knows our code and may already have let us in; only the answer got lost. So this is
    // a broken line, not a refusal: try again, but not forever, since we were never in.
    if (id == m_current && !m_joined && !m_autoRejoin && reason == "unreachable" &&
        attempt->joinSent && attempt->link && attempt->link->encrypted()) {
        m_autoRejoin = true;
        m_joinTriesLeft = kJoinTries;
    }
    if (attempt->link) {
        attempt->link->detach();
        attempt->link->close();
    }
    if (id == m_current) {
        m_current = 0;
        m_link.reset();
        m_waitingAtDoor = false;
        if (m_joined) {
            m_joined = false;
            m_sharePaused = false;
            LogInfo("signaling") << "Connection lost" << std::endl;
            m_failReason.clear();
        }
    }
    tryJoin();
    if (m_attempts.empty())
        roundFailed();
}

void SignalingClient::roundFailed() {
    // Blocked because of guesses from the same address: whoever was inside knows the code, and waits.
    const bool wait = m_failReason == "too_many_attempts" && m_autoRejoin && m_joinTriesLeft == 0;
    if (isFinal(m_failReason) && !wait) {
        const std::string reason = m_failReason;
        m_autoRejoin = false;
        if (m_joinErrorCb)
            m_joinErrorCb(reason);
        else
            setConnectionState("Disconnected");
        return;
    }
    if (m_failReason == "bad_address" && !m_autoRejoin) {
        setConnectionState("Invalid URL");
        return;
    }
    // Unexpected drop mid-session: schedule an auto-rejoin with backoff so a
    // Wi-Fi blip doesn't end the watch party. deliberate disconnect() clears
    // m_autoRejoin before closing, so it never reaches here armed.
    if (m_joinTriesLeft > 0 && --m_joinTriesLeft == 0)
        m_autoRejoin = false;
    if (m_autoRejoin && !m_roads.empty()) {
        m_reconnectPending = true;
        m_reconnectAt = std::chrono::steady_clock::now() + m_reconnectBackoff;
        LogInfo("signaling") << "Scheduling reconnect in "
                             << m_reconnectBackoff.count() << "ms" << std::endl;
        m_reconnectBackoff = std::min(m_reconnectBackoff * 2, std::chrono::milliseconds(10000));
        setConnectionState("Reconnecting");
        return;
    }
    setConnectionState("Disconnected");
}

void SignalingClient::setProxy(const std::string& url) {
    m_proxyUrl = url;
}

void SignalingClient::disconnect() {
    // On purpose: nobody needs to wait for us.
    if (m_joined && m_link)
        m_link->send(Link::Lane::Control, "{\"type\":\"leave\"}");
    resetSession();
    m_reconnectBackoff = std::chrono::milliseconds(1000);
    clearAttempts();
    m_roads.clear();
    m_secret.clear();
    m_via.clear();
    setConnectionState("Disconnected");
}

void SignalingClient::resetSession() {
    m_autoRejoin = false;
    m_joinTriesLeft = 0;
    m_reconnectPending = false;
    m_pendingOutgoing.clear();
    m_pendingBytes = 0;
    m_sessionCode.clear();
    m_role.clear();
    m_joined = false;
    m_waitingAtDoor = false;
    m_knock = false;
    m_mode.clear();
}

void SignalingClient::joinSession(const std::string& code, const std::string& role, const std::string& mode) {
    m_sessionCode = Trim(code);
    m_role = ToLower(Trim(role));
    m_mode = ToLower(Trim(mode));
    if (m_mode.empty())
        m_mode = "relay";
    if (m_joined && m_link)
        sendJoin(m_link);
    else
        tryJoin();
}

void SignalingClient::sendRelayVoiceStart() {
    nlohmann::json j;
    j["type"] = "relay_voice_start";
    j["code"] = m_sessionCode;
    queueOrSend(j, Link::Lane::Control);
}

void SignalingClient::sendRelayVoiceStop() {
    nlohmann::json j;
    j["type"] = "relay_voice_stop";
    j["code"] = m_sessionCode;
    queueOrSend(j, Link::Lane::Control);
}

void SignalingClient::sendRelayVoiceFrame(const std::vector<uint8_t>& data) {
    // Live audio: queued frames would play back late after a reconnect.
    if (data.empty())
        return;
    nlohmann::json j;
    j["type"] = "relay_voice_frame";
    j["code"] = m_sessionCode;
    j["data"] = Base64Encode(data);
    sendNow(j, Link::Lane::Voice);
}

std::string SignalingClient::connectionState() const {
    return m_connectionState;
}

bool SignalingClient::isConnected() const {
    return m_link && m_link->isOpen();
}

bool SignalingClient::isJoined() const {
    return m_joined;
}

std::string SignalingClient::sessionCode() const {
    return m_sessionCode;
}

void SignalingClient::setConnectionStateCallback(SimpleCallback cb) {
    m_connectionStateCb = std::move(cb);
}

void SignalingClient::setRelayVoiceStartCallback(SimpleCallback cb) {
    m_relayVoiceStartCb = std::move(cb);
}

void SignalingClient::setRelayVoiceStopCallback(SimpleCallback cb) {
    m_relayVoiceStopCb = std::move(cb);
}

void SignalingClient::setRelayVoiceFrameCallback(RelayVoiceFrameCallback cb) {
    m_relayVoiceFrameCb = std::move(cb);
}

void SignalingClient::setRelayStateCallback(RelayStateCallback cb) {
    m_relayStateCb = std::move(cb);
}

void SignalingClient::setRelayFileCallback(RelayFileCallback cb) {
    m_relayFileCb = std::move(cb);
}

void SignalingClient::setRelayChatCallback(RelayChatCallback cb) {
    m_relayChatCb = std::move(cb);
}

void SignalingClient::setRelayOpenUrlCallback(RelayOpenUrlCallback cb) {
    m_relayOpenUrlCb = std::move(cb);
}

void SignalingClient::setRelayReactionCallback(RelayReactionCallback cb) {
    m_relayReactionCb = std::move(cb);
}

void SignalingClient::setRelayBufferingCallback(RelayBufferingCallback cb) {
    m_relayBufferingCb = std::move(cb);
}

void SignalingClient::setRelayIntentCallback(RelayIntentCallback cb) {
    m_relayIntentCb = std::move(cb);
}

void SignalingClient::setPeerUpdateCallback(PeerUpdateCallback cb) {
    m_peerUpdateCb = std::move(cb);
}

void SignalingClient::setIdentity(const std::string& pid, const std::string& key) {
    m_pid = pid;
    m_pidKey = key;
}

void SignalingClient::setDisplayName(const std::string& name) {
    const std::string trimmed = Trim(name);
    if (trimmed == m_displayName)
        return;
    m_displayName = trimmed;
    // Already in a session: re-send `join` so the server roster (and every
    // peer's "X joined" list) picks up the new name. The server treats a
    // repeat join from the same socket as an update, not a new peer.
    if (m_joined && m_link)
        sendJoin(m_link);
}

void SignalingClient::setShareMetaCallback(ShareMetaCallback cb) {
    m_shareMetaCb = std::move(cb);
}

void SignalingClient::setShareChunkCallback(ShareChunkCallback cb) {
    m_shareChunkCb = std::move(cb);
}

void SignalingClient::setShareDoneCallback(ShareDoneCallback cb) {
    m_shareDoneCb = std::move(cb);
}

void SignalingClient::setJoinErrorCallback(JoinErrorCallback cb) {
    m_joinErrorCb = std::move(cb);
}

void SignalingClient::setHostKey(const std::string& key) {
    m_hostKey = key;
}

bool SignalingClient::sharePaused() const {
    return m_sharePaused;
}

size_t SignalingClient::bufferedAmount() const {
    return m_link ? m_link->bufferedAmount() : 0;
}

void SignalingClient::pumpEvents() {
    m_events.drain();
    maintain();
}

void SignalingClient::checkConnection() {
    if (m_reconnectPending) {
        m_reconnectAt = std::chrono::steady_clock::now();
        m_reconnectBackoff = std::chrono::milliseconds(1000);
    } else if (m_joined && m_checkStartMs == 0.0) {
        m_checkStartMs = SteadyNowMs();
        sendPing();
    }
}

void SignalingClient::maintain() {
    const double now = SteadyNowMs();
    // Nobody pumped for a while (sleep, a busy PC): silence then means nothing yet.
    const bool wasAway = m_lastPumpMs > 0.0 && now - m_lastPumpMs > 4000.0;
    m_lastPumpMs = now;

    if (m_reconnectPending) {
        if (std::chrono::steady_clock::now() < m_reconnectAt)
            return;
        m_reconnectPending = false;
        LogInfo("signaling") << "Reconnecting" << std::endl;
        startAttempts();
        return;
    }
    if (m_joined && m_link) {
        if (wasAway) {
            m_link->touch();
            checkConnection();
        }
        m_link->flush();
        if (now >= m_nextPingMs) {
            sendPing();
            m_nextPingMs = now + (m_quickPings > 0 ? 150.0 : kPingMs);
            m_quickPings = std::max(0, m_quickPings - 1);
        }
        const double heard = m_link->lastHeardMs();
        bool lost = now - heard > (m_hostIsV2 ? kSilentMs : kSilentOldMs);
        if (m_checkStartMs > 0.0) {
            if (heard > m_checkStartMs) {
                m_checkStartMs = 0.0;
            } else if (now - m_checkStartMs > (m_hostIsV2 ? kCheckMs : kSilentMs)) {
                m_checkStartMs = 0.0;
                lost = true;
            }
        }
        if (lost) {
            LogInfo("signaling") << "The host went silent" << std::endl;
            onLost(m_current, "unreachable");
        }
        return;
    }
    std::vector<uint64_t> start, late;
    for (const auto& attempt : m_attempts) {
        if (!attempt->started && now >= attempt->startAtMs)
            start.push_back(attempt->id);
        if (attempt->link)
            attempt->link->poll();
        if (attempt->joinSent && !m_waitingAtDoor && now - attempt->joinMs > kJoinTimeoutMs)
            late.push_back(attempt->id);
    }
    for (const uint64_t id : start) {
        const auto it = std::find_if(m_attempts.begin(), m_attempts.end(),
                                     [&](const auto& a) { return a->id == id; });
        if (it != m_attempts.end())
            startAttempt(**it);
    }
    for (const uint64_t id : late)
        onLost(id, "no_answer");
}

void SignalingClient::dispatch(const std::string& type, const nlohmann::json& j) {
    try {
        if (type == "peer_update" && j.contains("roster"))
            m_hostIsV2 = true;
        if (m_messageCb && m_messageCb(type, j))
            return;
        if (type == "relay_voice_start") {
            LogInfo("signaling") << "Relay voice start received" << std::endl;
            if (m_relayVoiceStartCb)
                m_relayVoiceStartCb();
        } else if (type == "relay_voice_stop") {
            LogInfo("signaling") << "Relay voice stop received" << std::endl;
            if (m_relayVoiceStopCb)
                m_relayVoiceStopCb();
        } else if (type == "relay_voice_frame") {
            std::string data = j.value("data", "");
            std::vector<uint8_t> bytes = Base64Decode(data);
            if (!bytes.empty() && m_relayVoiceFrameCb)
                m_relayVoiceFrameCb(bytes);
        } else if (type == "state") {
            double time = j.value("timestamp", 0.0);
            bool playing = j.value("playing", false);
            double speed = j.value("speed", 1.0);
            uint64_t seq = j.value("seq", 0ULL);
            double lat = j.value("lat", 0.0);
            if (m_relayStateCb)
                m_relayStateCb(time, playing, speed, seq, lat);
        } else if (type == "file") {
            long long size = j.value("size", 0LL);
            double duration = j.value("duration", 0.0);
            std::string hash = j.value("hash", "");
            if (m_relayFileCb)
                m_relayFileCb(static_cast<int64_t>(size), duration, hash);
        } else if (type == "chat") {
            std::string text = j.value("text", "");
            std::string sender = j.value("sender", "");
            std::string id = j.value("id", "");
            TruncateUtf8(sender, 64);
            TruncateUtf8(id, 64);
            if (!text.empty() && m_relayChatCb)
                m_relayChatCb(sender, text, id);
        } else if (type == "reaction") {
            std::string emoji = j.value("emoji", "");
            if (!emoji.empty() && emoji.size() <= 16 && m_relayReactionCb)
                m_relayReactionCb(emoji);
        } else if (type == "buffering") {
            std::string sender = j.value("sender", "");
            TruncateUtf8(sender, 64);
            if (!sender.empty() && m_relayBufferingCb)
                m_relayBufferingCb(sender, j.value("active", false));
        } else if (type == "open_url") {
            std::string url = j.value("url", "");
            if (!url.empty() && url.size() <= 2048 && m_relayOpenUrlCb)
                m_relayOpenUrlCb(url, j.value("repeat", false));
        } else if (type == "intent") {
            std::string action = j.value("action", "");
            double value = j.value("value", 0.0);
            if (!action.empty() && m_relayIntentCb)
                m_relayIntentCb(action, value);
        } else if (type == "share_meta") {
            std::string id = j.value("id", "");
            std::string name = j.value("name", "");
            std::string sender = j.value("sender", "");
            long long size = j.value("size", 0LL);
            int totalChunks = j.value("totalChunks", 0);
            if (m_shareMetaCb)
                m_shareMetaCb(id, name, static_cast<int64_t>(size), totalChunks, sender);
        } else if (type == "share_chunk") {
            std::string id = j.value("id", "");
            std::string data = j.value("data", "");
            int index = j.value("index", 0);
            std::vector<uint8_t> bytes = Base64Decode(data);
            if (m_shareChunkCb)
                m_shareChunkCb(id, index, bytes);
        } else if (type == "share_done") {
            std::string id = j.value("id", "");
            std::string sha1 = j.value("sha1", "");
            if (m_shareDoneCb)
                m_shareDoneCb(id, sha1);
        } else if (type == "share_flow") {
            m_sharePaused = j.value("paused", false);
        } else if (type == "peer_update") {
            bool hostOnline = j.value("host", false);
            int guestCount = j.value("guests", 0);
            std::vector<std::string> guestNames;
            if (j.contains("names") && j["names"].is_array()) {
                for (const auto& n : j["names"]) {
                    std::string name = n.is_string() ? n.get<std::string>() : std::string();
                    TruncateUtf8(name, 64);
                    guestNames.push_back(std::move(name));
                }
            }
            std::string hostName = j.value("hostName", "");
            TruncateUtf8(hostName, 64);
            if (m_peerUpdateCb)
                m_peerUpdateCb(hostOnline, guestCount, guestNames, hostName);
        } else {
            LogDebug("signaling") << "Signal ignored type " << type << std::endl;
        }
    } catch (const std::exception& e) {
        LogWarn("signaling") << "Dropped malformed message: " << e.what() << std::endl;
    }
}

void SignalingClient::setConnectionState(const std::string& state) {
    if (m_connectionState == state)
        return;
    LogInfo("signaling") << "Signaling state " << m_connectionState << " -> " << state << std::endl;
    m_connectionState = state;
    if (m_connectionStateCb)
        m_connectionStateCb();
}

void SignalingClient::sendRelayState(double time, bool playing, double speed, uint64_t seq,
                                     double latencySeconds) {
    nlohmann::json j;
    j["type"] = "state";
    j["code"] = m_sessionCode;
    j["timestamp"] = time;
    j["playing"] = playing;
    j["speed"] = speed;
    j["seq"] = seq;
    // Sender's one-way latency to the relay server; receivers add their own
    // half-RTT to estimate how stale `timestamp` is on arrival.
    j["lat"] = latencySeconds;
    queueOrSend(j, Link::Lane::Control);
}

void SignalingClient::sendPing() {
    if (!m_link || !m_link->isOpen())
        return; // stale pings are useless; never queue them
    nlohmann::json j;
    j["type"] = "ping";
    j["t"] = SteadyNowMs();
    m_link->send(Link::Lane::Control, DumpJson(j));
}

double SignalingClient::rttSeconds() const {
    return m_clock->rttMs() / 1000.0;
}

void SignalingClient::sendRelayFile(int64_t size, double duration, const std::string& hash) {
    nlohmann::json j;
    j["type"] = "file";
    j["code"] = m_sessionCode;
    j["size"] = static_cast<long long>(size);
    j["duration"] = duration;
    j["hash"] = hash;
    queueOrSend(j, Link::Lane::Control);
}

void SignalingClient::sendRelayChat(const std::string& sender, const std::string& text,
                                    const std::string& id) {
    nlohmann::json j;
    j["type"] = "chat";
    j["code"] = m_sessionCode;
    j["text"] = text;
    // Structured identity: sender travels out-of-band instead of being glued
    // into the text as "nick: ...", which broke down with multiple peers (and
    // with nicknames containing ": "). id keys the message for future
    // reply/reaction features.
    j["sender"] = sender;
    j["id"] = id;
    queueOrSend(j, Link::Lane::Chat);
}

void SignalingClient::sendRelayBuffering(const std::string& sender, bool active) {
    if (sender.empty())
        return;
    nlohmann::json j;
    j["type"] = "buffering";
    j["code"] = m_sessionCode;
    j["sender"] = sender;
    j["active"] = active;
    // Ephemeral status: never queue. A stale "buffering" replayed after a
    // reconnect would stick on every peer's screen forever.
    sendNow(j, Link::Lane::Chat);
}

void SignalingClient::sendRelayReaction(const std::string& emoji) {
    if (emoji.empty() || emoji.size() > 16)
        return;
    nlohmann::json j;
    j["type"] = "reaction";
    j["code"] = m_sessionCode;
    j["emoji"] = emoji;
    // Reactions are ephemeral; drop rather than queue when disconnected.
    sendNow(j, Link::Lane::Chat);
}

void SignalingClient::sendRelayOpenUrl(const std::string& url, bool repeat) {
    if (url.empty() || url.size() > 2048)
        return;
    nlohmann::json j;
    j["type"] = "open_url";
    j["code"] = m_sessionCode;
    j["url"] = url;
    if (repeat)
        j["repeat"] = true;
    queueOrSend(j, Link::Lane::Control);
}

void SignalingClient::sendRelayIntent(const std::string& action, double value) {
    if (action.empty())
        return;
    nlohmann::json j;
    j["type"] = "intent";
    j["code"] = m_sessionCode;
    j["action"] = action;
    j["value"] = value;
    queueOrSend(j, Link::Lane::Control);
}

void SignalingClient::sendShareMeta(const std::string& id, const std::string& name, int64_t size, int totalChunks, const std::string& sender) {
    nlohmann::json j;
    j["type"] = "share_meta";
    j["code"] = m_sessionCode;
    j["id"] = id;
    j["name"] = name;
    j["size"] = static_cast<long long>(size);
    j["totalChunks"] = totalChunks;
    j["sender"] = sender;
    queueOrSend(j, Link::Lane::Share);
}

void SignalingClient::sendShareChunk(const std::string& id, int index, const std::vector<uint8_t>& data) {
    nlohmann::json j;
    j["type"] = "share_chunk";
    j["code"] = m_sessionCode;
    j["id"] = id;
    j["index"] = index;
    j["data"] = Base64Encode(data);
    queueOrSend(j, Link::Lane::Share);
}

void SignalingClient::sendShareDone(const std::string& id, const std::string& sha1) {
    nlohmann::json j;
    j["type"] = "share_done";
    j["code"] = m_sessionCode;
    j["id"] = id;
    if (!sha1.empty())
        j["sha1"] = sha1;
    queueOrSend(j, Link::Lane::Share);
}

bool SignalingClient::sendMessage(const nlohmann::json& message, Link::Lane lane, bool offline) {
    return offline ? queueOrSend(message, lane) : sendNow(message, lane);
}

bool SignalingClient::sendBinary(Link::Lane lane, std::vector<uint8_t> data) {
    return m_joined && m_link && m_link->sendBinary(lane, std::move(data));
}

bool SignalingClient::sendNow(const nlohmann::json& message, Link::Lane lane) {
    return m_joined && m_link && m_link->send(lane, DumpJson(message));
}

bool SignalingClient::queueOrSend(const nlohmann::json& message, Link::Lane lane) {
    std::string payload = DumpJson(message);
    if (m_joined && m_link && m_link->send(lane, payload))
        return true;
    if (m_pendingOutgoing.size() >= kMaxPending || m_pendingBytes + payload.size() > kMaxPendingBytes)
        return false;
    m_pendingBytes += payload.size();
    m_pendingOutgoing.push_back({lane, std::move(payload)});
    return true;
}

void SignalingClient::flushPending() {
    if (!m_joined || !m_link)
        return;
    auto pending = std::move(m_pendingOutgoing);
    m_pendingOutgoing.clear();
    m_pendingBytes = 0;
    for (Pending& entry : pending)
        m_link->send(entry.lane, std::move(entry.payload));
}
