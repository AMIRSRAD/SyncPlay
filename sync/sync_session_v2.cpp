// The 2.0 part of SyncSession (docs/v2/SESSION-CORE.md): people, better sync, the host's film,
// and the roads into a room. Everything here runs inside tick(); messages from others are
// checked field by field before anything is done with them.
#include "sync_session.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>

#include "../core/json_utils.h"
#include "../core/logging.h"
#include "../core/port_mapping.h"
#include "../core/sha1.h"
#include "../core/string_utils.h"
#include "../core/test_mode.h"
#include "../network/room_code.h"
#include "../src/session/RemoteFile.h"

using nlohmann::json;

namespace {
constexpr double kPresenceMs = 5000.0;
constexpr double kSteerMs = 200.0;
constexpr double kStateTooOldMs = 6000.0; // the host repeats itself every second while playing
constexpr double kWaitAfterMs = 1000.0;   // a short hiccup is not worth stopping for
constexpr double kWaitAtMostMs = 30000.0; // for one person
constexpr double kSearchMs = 6000.0;      // for a room on this network
constexpr double kGatherMs = 1200.0;
constexpr size_t kMaxRoster = 128;

bool isPid(const std::string& text) {
    return text.size() == 16 && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::string textOf(const json& j, const char* key, size_t maxBytes) {
    std::string value = JsonValue(j, key, std::string());
    TruncateUtf8(value, maxBytes);
    return value;
}

double numberOf(const json& j, const char* key, double fallback) {
    const double value = JsonValue(j, key, fallback);
    return std::isfinite(value) ? value : fallback;
}

std::string pidOf(const json& j) {
    const std::string pid = JsonValue(j, "pid", std::string());
    return isPid(pid) ? pid : std::string();
}

std::string urlEncode(const std::string& text) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        const auto uc = static_cast<unsigned char>(c);
        if ((uc < 128 && std::isalnum(uc)) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(c);
        } else {
            out.push_back('%');
            out.push_back(hex[uc >> 4]);
            out.push_back(hex[uc & 15]);
        }
    }
    return out;
}

std::string urlDecode(const std::string& text) {
    const auto digit = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && digit(text[i + 1]) >= 0 && digit(text[i + 2]) >= 0) {
            out.push_back(static_cast<char>(digit(text[i + 1]) * 16 + digit(text[i + 2])));
            i += 2;
        } else {
            out.push_back(text[i] == '+' ? ' ' : text[i]);
        }
    }
    return out;
}

// Addresses in links come from strangers: relay schemes only, bounded, nothing odd inside.
bool isRelayUrl(const std::string& url) {
    if (url.empty() || url.size() > 2048)
        return false;
    for (const char c : url)
        if (static_cast<unsigned char>(c) <= ' ' || c == 0x7f)
            return false;
    const std::string lower = ToLower(url);
    for (const char* scheme : {"ws://", "wss://", "http://", "https://"})
        if (StartsWith(lower, scheme) && lower.size() > std::string(scheme).size())
            return true;
    return false;
}

// "192.168.1.5:49152", "my-pc:49152": an address somebody typed without "ws://".
bool isBareAddress(const std::string& text) {
    const size_t colon = text.rfind(':');
    const bool port = colon != std::string::npos && colon > 0 && colon + 1 < text.size() &&
                      text.size() - colon <= 6 &&
                      std::all_of(text.begin() + colon + 1, text.end(),
                                  [](char c) { return c >= '0' && c <= '9'; });
    const std::string host = port ? text.substr(0, colon) : text;
    const bool ip = std::count(host.begin(), host.end(), '.') == 3 &&
                    host.find_first_not_of("0123456789.") == std::string::npos;
    return ip || (port && host.find_first_not_of(
                              "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-[]:") ==
                              std::string::npos);
}
} // namespace

// ---------------------------------------------------------------- settings and housekeeping

void SyncSession::setOptions(const SessionOptions& options) {
    m_options = options;
    if (m_hostingSession)
        applyHostOptions();
}

void SyncSession::applyHostOptions() {
    if (!m_options.waitForEveryone && m_holding)
        releaseHold(true);
    updateFilmOffer();
    m_signalingServer.allowKnocks(m_options.announceOnLan);
    startInternetRoad();
    startDirectRoad();
    updateAnnouncement();
    updateReach();
}

void SyncSession::setEvents(Events events) {
    m_eventsV2 = std::move(events);
}

void SyncSession::setResumeCode(const std::string& code) { m_resumeCode = Trim(code); }

bool SyncSession::guestControlAllowed() const {
    return m_hostingSession ? m_allowGuestControl : m_guestControl;
}

void SyncSession::setWake(std::function<void()> wake) {
    std::lock_guard lock(m_wake->mutex);
    m_wake->fn = std::move(wake);
}

int SyncSession::msUntilTick() const {
    if (m_shareSendActive || !m_incomingShares.empty())
        return 10;
    if (!m_sessionActive)
        return 1000;
    const double now = SteadyNowMs();
    double wait = 500.0; // pings, silence, the router: nothing that is noticed
    if (m_signalingClient.busy() || m_joinSearchMs > 0.0)
        wait = 50.0;
    else if (m_player && m_player->isPlaying() && !m_hostingSession)
        wait = 40.0; // follows the host
    else if (m_holding || m_selfBufferingSince > 0.0 || !m_bufferingSince.empty() || m_pendingSeek)
        wait = 100.0;
    if (m_countdownAtMs > 0.0)
        wait = std::min(wait, m_countdownAtMs - now);
    return static_cast<int>(std::clamp(std::ceil(wait), 1.0, 1000.0));
}

void SyncSession::networkChanged() {
    m_networkChangedMs = SteadyNowMs();
    m_signalingClient.checkConnection();
}

void SyncSession::resetV2() {
    m_roster.clear();
    m_rosterFromHost = false;
    m_rosterDirty = true;
    m_guestControl = true;
    m_hostName.clear();
    m_legacyCallOn = false;
    m_selfReady = m_selfInCall = m_selfMuted = false;
    m_lastPresenceMs = 0.0;
    m_lastPresence.clear();
    m_sharePid.clear();
    m_selfPid = PidFromKey(m_selfKey);

    m_hostHead.reset();
    m_myHead.reset();
    m_sync.resetCorrection();
    m_hostHeadExact = false;
    m_lastStateMs = 0.0;
    m_sent = {};
    m_pendingSeek = {};
    m_askedAction.clear();
    m_selfBufferingSince = 0.0;
    m_stalled = false;
    m_bufferingSince.clear();
    m_waitedSince.clear();
    m_gaveUpOn.clear();
    const bool waiting = std::exchange(m_holding, false) | std::exchange(m_toldWaiting, false);
    if (waiting && m_eventsV2.waitingFor)
        m_eventsV2.waitingFor(std::string(), 0);
    cancelCountdown(false);

    const bool hadFilm = m_hostMedia.size > 0;
    m_hostMedia = {};
    m_offeredStream.clear();
    m_filmAnnounced = false;
    if (m_remoteSource)
        m_remoteSource->close();
    m_remoteSource.reset();
    m_signalingClient.setDataSink(nullptr);
    if (hadFilm && m_eventsV2.hostMedia)
        m_eventsV2.hostMedia();

    m_browsingForJoin = false;
    m_joinSearchMs = 0.0;
    if (!m_browsing)
        m_browser.reset();
    m_networkWatch.stop();
    m_networkChangedMs = 0.0;
    m_lastTickMs = 0.0;
    m_wokeUp = false;
    if (!m_knocks.empty()) {
        m_knocks.clear();
        if (m_eventsV2.knocks)
            m_eventsV2.knocks();
    }
}

void SyncSession::tickV2(double now) {
    if (m_sessionActive) {
        if (m_lastTickMs > 0.0 && now - m_lastTickMs > 5000.0) { // slept, or something froze us
            m_wokeUp = true;
            m_networkChangedMs = now;
        }
        if (m_countdownAtMs > 0.0 && now >= m_countdownAtMs && m_player) {
            const double at = std::exchange(m_countdownAtMs, 0.0);
            m_player->play();
            if (m_hostingSession) {
                sendState({});
            } else {
                m_hostHead.reset();
                m_hostHead.sample(m_countdownFrom, at, m_remoteSpeedKnown ? m_remoteSpeed : 1.0);
                m_hostHeadExact = true;
                m_lastStateMs = now;
                m_myHead.reset();
                m_remotePlayingKnown = m_remotePlaying = true;
            }
        }
        if (m_pendingSeek && now > m_pendingSeek.untilMs)
            m_pendingSeek = {};
        if (m_hostingSession)
            holdForOthers(now);
        else
            steerGuest(now);
        sendPresence(false);

        if (now - m_lastSlowTickMs >= 1000.0) {
            m_lastSlowTickMs = now;
            if (m_hostingSession) {
                updateAnnouncement();
                updateReach();
            }
        }
        // Several notices come in a row while Windows sorts itself out.
        if (m_networkChangedMs > 0.0 && now - m_networkChangedMs > 2000.0) {
            m_networkChangedMs = 0.0;
            m_signalingClient.checkConnection();
            if (m_hostingSession) {
                m_serverUrl = m_signalingServer.serverUrl();
                std::string seen;
                for (const auto& address : m_signalingServer.lanAddresses())
                    seen += address + " ";
                if (seen != m_networkSeen || m_wokeUp) {
                    LogInfo("session") << "The network has changed; opening the roads again" << std::endl;
                    closeRoads();
                    openRoads();
                }
            }
            m_wokeUp = false;
        }
    }
    if (m_browsingForJoin && m_browser && !m_signalingClient.isJoined()) {
        std::vector<SignalingClient::Road> found;
        for (const LanRoom& room : m_browser->rooms())
            if (isRelayUrl(room.address))
                found.push_back({"lan", room.address, true, true});
        if (m_signalingClient.busy()) {
            for (const auto& road : found)
                m_signalingClient.addRoad(road);
        } else if (!found.empty() && now - m_joinSearchMs >= kGatherMs) {
            m_signalingClient.connectByRoads(found, m_joinCode);
            if (m_sessionActive)
                m_signalingClient.joinSession(m_joinCode, "guest", "relay");
        } else if (now - m_joinSearchMs > kSearchMs) {
            failJoin("no_host");
        }
    }
    if (std::exchange(m_rosterDirty, false) && m_eventsV2.roster)
        m_eventsV2.roster();
}

// ---------------------------------------------------------------- messages

bool SyncSession::onMessage(const std::string& type, const json& j) {
    const std::string pid = pidOf(j);
    if (type == "state") {
        if (m_hostingSession)
            return true;
        if (!m_rosterFromHost || !j.contains("at"))
            return false; // 1.x host
        onStateV2(j);
        return true;
    }
    if (type == "peer_update") {
        const auto roster = j.find("roster");
        m_rosterFromHost = roster != j.end() && roster->is_array();
        if (m_rosterFromHost)
            onRosterV2(j);
        return false; // counts and names are handled as ever
    }
    if (type == "intent") {
        const std::string action = JsonValue(j, "action", std::string());
        if (action.size() <= 32)
            applyControlIntent(action, numberOf(j, "value", 0.0), pid);
        return true;
    }
    if (type == "file") {
        if (m_hostingSession)
            return true;
        const int64_t size = JsonValue(j, "size", int64_t{0});
        const double duration = std::max(0.0, numberOf(j, "duration", 0.0));
        HostMedia media;
        if (size > 0) {
            media.title = textOf(j, "name", 300);
            std::replace_if(media.title.begin(), media.title.end(), [](char c) {
                return static_cast<unsigned char>(c) < ' ' || c == 0x7f;
            }, ' ');
            media.size = size;
            media.duration = duration;
            const std::string stream = JsonValue(j, "stream", std::string());
            if (m_rosterFromHost && isPid(stream))
                media.streamId = stream;
        }
        if (m_remoteSource)
            m_remoteSource->setOffer(media.streamId, media.size);
        const bool changed = media.title != m_hostMedia.title || media.size != m_hostMedia.size ||
                             media.streamId != m_hostMedia.streamId ||
                             media.duration != m_hostMedia.duration;
        m_hostMedia = media;
        onRelayFileReceived(size, duration, textOf(j, "hash", 4096));
        if (changed && m_eventsV2.hostMedia)
            m_eventsV2.hostMedia();
        return true;
    }
    if (type == "chat") {
        if (!m_eventsV2.chat)
            return false;
        onChatV2(j);
        return true;
    }
    if (type == "reaction") {
        const std::string emoji = JsonValue(j, "emoji", std::string());
        if (!m_eventsV2.reaction)
            return false;
        if (!emoji.empty() && emoji.size() <= 32)
            m_eventsV2.reaction(pid, emoji);
        return true;
    }
    if (type == "buffering") {
        const bool active = JsonValue(j, "active", false);
        for (RosterEntry& entry : m_roster) {
            // Rooms of 1.x hosts have names only.
            if (pid.empty() ? entry.name == textOf(j, "sender", 64) : entry.pid == pid)
                entry.buffering = active;
        }
        if (m_hostingSession && !pid.empty()) {
            if (active) {
                m_bufferingSince.emplace(pid, SteadyNowMs());
            } else {
                m_bufferingSince.erase(pid);
                m_gaveUpOn.erase(pid);
            }
        }
        markRoster();
        return false;
    }
    if (type == "share_meta") {
        m_sharePid = pid;
        return false;
    }
    if (type == "share_chunk" || type == "share_done") {
        // Only the one who offered a file may fill or end it.
        const auto share = m_incomingShares.find(JsonValue(j, "id", std::string()));
        if (share != m_incomingShares.end() && share->second.pid != pid)
            return true;
    }
    if (type == "share_chunk") {
        onShareChunkReceived(JsonValue(j, "id", std::string()), JsonValue(j, "index", -1),
                             JsonValue(j, "data", std::string()));
        return true;
    }
    if (type == "relay_voice_start" || type == "relay_voice_stop") {
        m_legacyCallOn = type == "relay_voice_start";
        markRoster();
        return false;
    }
    if (type == "let_in") {
        m_sessionCode = m_signalingClient.sessionCode();
        updateStatus();
        return true;
    }
    if (type == "countdown") {
        onCountdown(j);
        return true;
    }
    if (type == "chat_react") {
        const std::string emoji = JsonValue(j, "emoji", std::string());
        const std::string id = textOf(j, "id", 64);
        if (!id.empty() && !emoji.empty() && emoji.size() <= 32 && m_eventsV2.chatReaction)
            m_eventsV2.chatReaction(id, emoji, JsonValue(j, "on", false), pid);
        return true;
    }
    if (type == "typing") {
        if (!pid.empty() && m_eventsV2.typing)
            m_eventsV2.typing(pid, JsonValue(j, "on", false));
        return true;
    }
    if (type == "seen") {
        const std::string id = textOf(j, "id", 64);
        if (!pid.empty() && !id.empty() && m_eventsV2.seen)
            m_eventsV2.seen(pid, id);
        return true;
    }
    if (type == "presence" || type == "call") {
        for (RosterEntry& entry : m_roster) {
            if (pid.empty() || entry.pid != pid)
                continue;
            entry.muted = JsonValue(j, "muted", false);
            entry.inCall = JsonValue(j, type == "call" ? "on" : "call", false);
            if (type == "presence") {
                entry.ready = JsonValue(j, "ready", false);
                entry.file = textOf(j, "file", 16);
                entry.time = std::max(-1.0, numberOf(j, "time", -1.0));
                entry.pingMs = static_cast<int>(std::clamp(numberOf(j, "ping", -1.0), -1.0, 60000.0));
            }
        }
        markRoster();
        return true;
    }
    return false;
}

void SyncSession::onRosterV2(const json& j) {
    const bool known = !m_roster.empty();
    const std::string you = JsonValue(j, "you", std::string());
    if (isPid(you))
        m_selfPid = you;
    const std::vector<RosterEntry> before = std::move(m_roster);
    m_roster.clear();
    const auto find = [](const std::vector<RosterEntry>& list, const std::string& pid) {
        return std::find_if(list.begin(), list.end(), [&](const RosterEntry& e) { return e.pid == pid; });
    };
    for (const json& item : j["roster"]) {
        if (m_roster.size() >= kMaxRoster)
            break;
        const std::string pid = pidOf(item);
        if (pid.empty() || find(m_roster, pid) != m_roster.end())
            continue;
        RosterEntry entry;
        if (const auto old = find(before, pid); old != before.end())
            entry = *old; // what they told about themselves
        entry.pid = pid;
        entry.name = textOf(item, "name", 64);
        entry.host = JsonValue(item, "host", false);
        entry.v2 = JsonValue(item, "v2", false);
        entry.away = JsonValue(item, "away", false);
        entry.self = pid == m_selfPid;
        if (entry.away)
            entry.buffering = entry.inCall = false;
        if (entry.host)
            m_hostName = entry.name;
        if (entry.away || !entry.v2) // only 2.x guests are waited for
            m_bufferingSince.erase(pid);
        m_roster.push_back(std::move(entry));
    }
    const auto label = [](const RosterEntry& e) {
        return !e.name.empty() ? e.name : e.host ? std::string("Host") : std::string("Guest");
    };
    for (const RosterEntry& entry : m_roster) {
        if (!entry.self && (known || entry.host) && find(before, entry.pid) == before.end())
            dispatchAction(label(entry) + " joined");
    }
    for (const RosterEntry& entry : before) {
        if (entry.self || find(m_roster, entry.pid) != m_roster.end())
            continue;
        m_bufferingSince.erase(entry.pid);
        m_gaveUpOn.erase(entry.pid);
        if (!entry.pid.empty())
            dispatchAction(label(entry) + " left");
    }
    const bool control = JsonValue(j, "guestControl", true);
    if (control != m_guestControl) {
        m_guestControl = control;
        dispatchStatus();
    }
}

std::vector<SyncSession::RosterEntry> SyncSession::roster() const {
    if (!m_sessionActive)
        return {};
    std::vector<RosterEntry> out = m_roster;
    auto self = std::find_if(out.begin(), out.end(), [](const RosterEntry& e) { return e.self; });
    if (self == out.end()) {
        RosterEntry entry;
        entry.pid = m_selfPid;
        entry.self = true;
        entry.host = m_hostingSession;
        out.push_back(std::move(entry));
        self = out.end() - 1;
    }
    self->name = m_nickname;
    self->v2 = true;
    self->away = false;
    self->ready = m_selfReady;
    self->file = m_selfFile;
    self->inCall = m_selfInCall;
    self->muted = m_selfMuted;
    self->buffering = m_localBuffering;
    self->time = nothingLoaded() ? -1.0 : m_player->currentTime();
    self->pingMs = m_hostingSession ? 0 : static_cast<int>(std::lround(m_signalingClient.rttSeconds() * 1000.0));
    for (RosterEntry& entry : out) {
        if (!entry.self && !entry.v2 && legacyCallPossible())
            entry.inCall = m_legacyCallOn;
    }
    return out;
}

const std::string& SyncSession::selfPid() const { return m_selfPid; }

std::string SyncSession::nameOf(const std::string& pid) const {
    if (pid.empty())
        return {};
    if (pid == m_selfPid)
        return selfName();
    for (const RosterEntry& entry : m_roster)
        if (entry.pid == pid)
            return entry.name;
    return {};
}

std::string SyncSession::selfName() const {
    return m_nickname.empty() ? std::string("Guest") : m_nickname;
}

bool SyncSession::nothingLoaded() const {
    return !m_player || (!m_player->isPlaying() && m_player->duration() <= 0.0);
}

void SyncSession::removePeer(const std::string& pid) {
    if (!m_hostingSession)
        return;
    m_signalingServer.removePeer(pid);
    // They know the code, and the password, and an app gets a new id at every start.
    m_passwordWorks = false;
    newCode();
}

std::vector<SyncSession::Knock> SyncSession::pendingKnocks() const { return m_knocks; }

void SyncSession::answerKnock(const std::string& pid, bool allow) {
    if (m_hostingSession)
        m_signalingServer.answerKnock(pid, allow);
}

void SyncSession::setPresence(bool ready, const std::string& file) {
    m_selfReady = ready;
    m_selfFile = file;
    TruncateUtf8(m_selfFile, 16);
    markRoster();
    sendPresence(false);
}

void SyncSession::sendPresence(bool force) {
    if (!m_rosterFromHost || !m_signalingClient.isJoined())
        return;
    const double now = SteadyNowMs();
    const std::string key = m_selfFile + (m_selfReady ? "|r" : "|") + (m_selfInCall ? "c" : "") +
                            (m_selfMuted ? "m" : "");
    if (!force && key == m_lastPresence && now - m_lastPresenceMs < kPresenceMs)
        return;
    m_lastPresence = key;
    m_lastPresenceMs = now;
    const double time = nothingLoaded() ? -1.0 : std::round(m_player->currentTime() * 10.0) / 10.0;
    m_signalingClient.sendMessage(
        {{"type", "presence"},
         {"ready", m_selfReady},
         {"file", m_selfFile},
         {"time", time},
         {"call", m_selfInCall},
         {"muted", m_selfMuted},
         {"ping", m_hostingSession ? 0.0 : std::round(m_signalingClient.rttSeconds() * 1000.0)}},
        Link::Lane::Chat);
}

// ---------------------------------------------------------------- chat and calls

bool SyncSession::sendChat(const ChatMessage& message) {
    const std::string body = Trim(message.text);
    if (!m_sessionActive || (body.empty() && message.imageShareId.empty()))
        return false;
    json j{{"type", "chat"}, {"code", m_sessionCode}, {"text", body}, {"sender", selfName()}};
    j["id"] = message.id.empty() ? m_selfPid + "-" + std::to_string(++m_chatCounter) : message.id;
    if (message.film >= 0.0 && std::isfinite(message.film))
        j["film"] = message.film;
    if (!message.replyId.empty()) {
        std::string quoted = message.replyText;
        TruncateUtf8(quoted, 480); // about 120 letters in any script
        j["replyTo"] = {{"id", message.replyId}, {"sender", message.replySender}, {"text", quoted}};
    }
    if (!message.imageShareId.empty())
        j["image"] = message.imageShareId;
    // Written while the connection is down: goes out when it is back.
    return m_signalingClient.sendMessage(j, Link::Lane::Chat, true);
}

void SyncSession::onChatV2(const json& j) {
    ChatMessage message;
    message.pid = pidOf(j);
    message.id = textOf(j, "id", 64);
    message.text = textOf(j, "text", 8 * 1024);
    message.imageShareId = textOf(j, "image", 64);
    if (message.text.empty() && message.imageShareId.empty())
        return;
    // The name everybody sees in the list, not whatever the message claims.
    message.sender = nameOf(message.pid);
    if (message.sender.empty())
        message.sender = textOf(j, "sender", 64);
    if (message.sender.empty()) {
        dispatchChat({}, message.text, message.id); // very old peers
        return;
    }
    message.film = std::max(-1.0, numberOf(j, "film", -1.0));
    if (const auto reply = j.find("replyTo"); reply != j.end() && reply->is_object()) {
        message.replyId = textOf(*reply, "id", 64);
        message.replySender = textOf(*reply, "sender", 64);
        message.replyText = textOf(*reply, "text", 480);
    }
    m_eventsV2.chat(message);
}

void SyncSession::sendChatReaction(const std::string& messageId, const std::string& emoji, bool on) {
    if (m_rosterFromHost && !messageId.empty() && !emoji.empty() && emoji.size() <= 32)
        m_signalingClient.sendMessage({{"type", "chat_react"}, {"id", messageId}, {"emoji", emoji}, {"on", on}},
                                      Link::Lane::Chat, true);
}

void SyncSession::sendTyping(bool on) {
    if (m_rosterFromHost)
        m_signalingClient.sendMessage({{"type", "typing"}, {"on", on}}, Link::Lane::Chat);
}

void SyncSession::sendSeen(const std::string& messageId) {
    if (m_rosterFromHost && !messageId.empty())
        m_signalingClient.sendMessage({{"type", "seen"}, {"id", messageId}}, Link::Lane::Chat);
}

void SyncSession::sendCall(bool on, bool muted) {
    m_selfInCall = on;
    m_selfMuted = muted;
    markRoster();
    if (!m_rosterFromHost)
        return; // told in the first presence message once we know the host is 2.x
    m_signalingClient.sendMessage({{"type", "call"}, {"on", on}, {"muted", muted}}, Link::Lane::Chat);
}

void SyncSession::sendVoice(const std::vector<uint8_t>& frame) {
    if (!m_rosterFromHost || frame.size() < 3 || frame.size() > 1400)
        return;
    std::vector<uint8_t> data(9, 0); // the server writes the pid
    data[0] = 'V';
    data.insert(data.end(), frame.begin(), frame.end());
    m_signalingClient.sendBinary(Link::Lane::Voice, std::move(data));
}

void SyncSession::onVoiceFrame(const std::vector<uint8_t>& data) {
    if (!m_eventsV2.voice || data.size() < 12)
        return;
    static const char hex[] = "0123456789abcdef";
    std::string pid;
    for (size_t i = 1; i < 9; ++i) {
        pid.push_back(hex[data[i] >> 4]);
        pid.push_back(hex[data[i] & 15]);
    }
    m_eventsV2.voice(pid, std::vector<uint8_t>(data.begin() + 9, data.end()));
}

bool SyncSession::legacyCallPossible() const {
    return m_sessionActive && m_signalingClient.isConnected() && m_signalingClient.isJoined() &&
           m_relayHostOnline && m_relayGuestCount == 1;
}

void SyncSession::sendLegacyCall(bool on) {
    if (!legacyCallPossible())
        return;
    if (on)
        m_signalingClient.sendRelayVoiceStart();
    else
        m_signalingClient.sendRelayVoiceStop();
}

void SyncSession::sendLegacyVoice(const std::vector<uint8_t>& pcm) {
    if (legacyCallPossible())
        m_signalingClient.sendRelayVoiceFrame(pcm); // itself drops when offline
}

// ---------------------------------------------------------------- playback: the host

void SyncSession::announceAction(const std::string&, const std::string& name,
                                 const std::string& action, double value) {
    if (m_eventsV2.action) {
        m_eventsV2.action(name, action, value);
        return;
    }
    if (action == "play") {
        dispatchAction("Play");
    } else if (action == "pause") {
        dispatchAction("Pause");
    } else if (action == "speed") {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "Speed %.2fx", value);
        dispatchAction(buf);
    }
}

// What has changed since the last state we sent, and who did it.
SyncSession::Attribution SyncSession::describeLocalAction() {
    if (!m_sent.valid)
        return {};
    const double now = SteadyNowMs();
    const bool playing = m_player->isPlaying();
    const double time = m_player->currentTime();
    const double speed = m_player->speed();
    if (m_pendingSeek && std::abs(time - m_pendingSeek.value) < 2.0) {
        Attribution who = std::exchange(m_pendingSeek, {});
        who.value = time;
        return who;
    }
    Attribution who{m_selfPid, selfName(), {}, 0.0};
    const double expected =
        m_sent.time + (m_sent.playing ? (now - m_sent.atMs) / 1000.0 * m_sent.speed : 0.0);
    const bool ended = !playing && m_player->duration() > 0.0 && time >= m_player->duration() - 0.75;
    if (playing != m_sent.playing) {
        if (!ended)
            who.act = playing ? "play" : "pause";
    } else if (std::abs(speed - m_sent.speed) > 0.001) {
        who.act = "speed";
        who.value = speed;
    } else if (std::abs(time - expected) > 0.75) {
        who.act = "seek";
        who.value = time;
    }
    return who;
}

void SyncSession::sendState(const Attribution& who) {
    if (!m_player || !m_hostingSession)
        return;
    if (m_stateBroadcastSuppressed)
        return; // mid-reload position would be garbage; periodic sends resume after
    SyncState s = m_sync.captureState();
    const double at = SteadyNowMs();
    const bool held = m_holding || m_stalled;
    if (held)
        s.playing = false;
    s.seq = ++m_localStateSeq;
    m_sent = {true, s.playing, s.time, at, s.speed};
    m_lastSend = std::chrono::steady_clock::now();
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined())
        return;
    if (!m_localFile.valid || m_relayGuestCount <= 0)
        return;
    json j{{"type", "state"}, {"code", m_sessionCode}, {"timestamp", s.time}, {"playing", s.playing},
           {"speed", s.speed}, {"seq", s.seq},
           // For 1.x guests: our one-way latency to the relay server; they add their own half
           // round trip to estimate how stale `timestamp` is. 2.x guests use `at`.
           {"lat", m_signalingClient.rttSeconds() * 0.5},
           {"at", at}};
    if (who) {
        j["act"] = who.act;
        j["by"] = who.name;
        j["byPid"] = who.pid;
        if (who.act != "play" && who.act != "pause")
            j["val"] = who.value;
    } else if (held) {
        // Repeated with every state, so that newcomers know why nothing moves.
        j["act"] = "wait";
        std::string pid = m_selfPid;
        double left = kWaitAtMostMs;
        if (m_holding && !m_waitedSince.empty()) {
            pid = m_waitedSince.begin()->first;
            left -= at - m_waitedSince.begin()->second;
        }
        j["by"] = nameOf(pid);
        j["byPid"] = pid;
        j["val"] = std::max(1.0, std::ceil(left / 1000.0));
    }
    m_signalingClient.sendMessage(j, Link::Lane::Control);
}

// Everybody waits for a guest whose film is loading, and for ours.
void SyncSession::holdForOthers(double now) {
    if (!m_player || m_stateBroadcastSuppressed)
        return;
    const bool stalled = m_selfBufferingSince > 0.0 && now - m_selfBufferingSince > 500.0 &&
                         m_player->isPlaying();
    if (stalled != m_stalled) {
        // Our clock would run on for the guests while our film stands still.
        m_stalled = stalled;
        sendState({});
    }
    if (!m_options.waitForEveryone)
        return;

    std::vector<std::string> waiting;
    // Only for 2.x guests: a 1.x app may not say that it is ready again while we are paused.
    for (const auto& [pid, since] : m_bufferingSince) {
        const bool v2 = std::any_of(m_roster.begin(), m_roster.end(),
                                    [&](const RosterEntry& e) { return e.pid == pid && e.v2; });
        if (v2 && now - since >= kWaitAfterMs && !m_gaveUpOn.contains(pid))
            waiting.push_back(pid);
    }

    if (!m_holding) {
        if (waiting.empty() || !m_player->isPlaying() || m_stalled || m_countdownAtMs > 0.0)
            return;
        m_holding = true;
        m_holdSinceMs = now;
        m_lastHoldEventMs = 0.0;
        m_waitedSince.clear();
        for (const std::string& pid : waiting)
            m_waitedSince[pid] = now;
        m_player->pause();
        sendState({});
    }
    std::erase_if(m_waitedSince, [&](const auto& entry) {
        return std::find(waiting.begin(), waiting.end(), entry.first) == waiting.end();
    });
    for (const std::string& pid : waiting)
        m_waitedSince.emplace(pid, now);
    std::vector<std::string> tooLong;
    for (const auto& [pid, since] : m_waitedSince)
        if (now - since >= kWaitAtMostMs)
            tooLong.push_back(pid);
    for (const std::string& pid : tooLong) {
        m_gaveUpOn.insert(pid);
        m_waitedSince.erase(pid);
        const std::string name = nameOf(pid);
        LogInfo("session") << "Going on without a guest that is still loading" << std::endl;
        sendState({pid, name, "wait", 0.0}); // 0 seconds more: we have given up
        if (m_eventsV2.waitingFor)
            m_eventsV2.waitingFor(name, 0);
    }
    if (m_waitedSince.empty()) {
        releaseHold(true);
        return;
    }
    if (now - m_lastHoldEventMs >= 1000.0) {
        m_lastHoldEventMs = now;
        const auto& [pid, since] = *m_waitedSince.begin();
        if (m_eventsV2.waitingFor)
            m_eventsV2.waitingFor(nameOf(pid), std::max(1, static_cast<int>((kWaitAtMostMs - (now - since)) / 1000.0)));
    }
}

void SyncSession::releaseHold(bool play) {
    if (!std::exchange(m_holding, false))
        return;
    m_waitedSince.clear();
    if (play) {
        if (m_player)
            m_player->play();
        sendState({});
    } else { // somebody decided to go on; do not stop again for the same people
        for (const auto& entry : m_bufferingSince)
            m_gaveUpOn.insert(entry.first);
    }
    if (m_eventsV2.waitingFor)
        m_eventsV2.waitingFor(std::string(), 0);
}

void SyncSession::startCountdown(int seconds) {
    if (!m_hostingSession || !m_player)
        return;
    if (seconds <= 0) {
        cancelCountdown(true);
        return;
    }
    if (m_holding)
        releaseHold(false);
    m_player->pause();
    sendState({}); // everybody goes to this place and waits
    const double wait = std::min(seconds, 60);
    m_countdownFrom = m_player->currentTime();
    m_countdownAtMs = SteadyNowMs() + wait * 1000.0;
    m_signalingClient.sendMessage({{"type", "countdown"}, {"at", m_countdownAtMs}, {"from", m_countdownFrom}},
                                  Link::Lane::Control);
    if (m_eventsV2.countdown)
        m_eventsV2.countdown(wait);
}

void SyncSession::cancelCountdown(bool tellOthers) {
    if (std::exchange(m_countdownAtMs, 0.0) <= 0.0)
        return;
    if (tellOthers && m_hostingSession)
        m_signalingClient.sendMessage({{"type", "countdown"}, {"at", 0.0}, {"from", m_countdownFrom}},
                                      Link::Lane::Control);
    if (m_eventsV2.countdown)
        m_eventsV2.countdown(0.0);
}

// ---------------------------------------------------------------- playback: a guest

void SyncSession::onCountdown(const json& j) {
    if (m_hostingSession)
        return;
    const double at = numberOf(j, "at", 0.0);
    const auto hostNow = m_signalingClient.hostClockMs();
    const double left = hostNow ? at - *hostNow : 0.0;
    if (at <= 0.0 || left <= 0.0 || left > 120000.0) {
        cancelCountdown(false);
        return;
    }
    m_countdownFrom = std::max(0.0, numberOf(j, "from", 0.0));
    m_countdownAtMs = SteadyNowMs() + left;
    if (m_eventsV2.countdown)
        m_eventsV2.countdown(left / 1000.0);
}

void SyncSession::onStateV2(const json& j) {
    const uint64_t seq = JsonValue(j, "seq", uint64_t{0});
    if (seq <= m_lastRemoteSeq)
        return;
    const double time = numberOf(j, "timestamp", -1.0);
    const double speed = numberOf(j, "speed", 1.0);
    const bool playing = JsonValue(j, "playing", false);
    if (time < 0.0 || time > 1e7 || speed < 0.05 || speed > 16.0)
        return;
    // Where the host is right now: it said when, on its own clock, it was at `time`.
    const double now = SteadyNowMs();
    const auto hostNow = m_signalingClient.hostClockMs();
    double age = 0.0;
    if (playing)
        age = hostNow ? std::clamp((*hostNow - numberOf(j, "at", *hostNow)) / 1000.0, 0.0, 10.0)
                      : std::clamp(m_signalingClient.rttSeconds() * 0.5, 0.0, 1.0);
    const double position = time + age * speed;

    const bool first = m_lastRemoteSeq == 0;
    m_lastRemoteSeq = seq;
    m_lastRemoteTime = position;
    m_lastRemoteAt = std::chrono::steady_clock::now();
    m_lastStateMs = now;

    // Who did it.
    const std::string act = textOf(j, "act", 16);
    const std::string byPid = JsonValue(j, "byPid", std::string());
    std::string by = isPid(byPid) ? nameOf(byPid) : std::string();
    if (by.empty())
        by = textOf(j, "by", 64);
    if (act == "wait") {
        const int left = static_cast<int>(std::clamp(numberOf(j, "val", 1.0), 0.0, 60.0));
        m_toldWaiting = left > 0;
        if (m_eventsV2.waitingFor)
            m_eventsV2.waitingFor(by, left);
    } else if (std::exchange(m_toldWaiting, false) && m_eventsV2.waitingFor) {
        m_eventsV2.waitingFor(std::string(), 0);
    }
    if (!first && byPid != m_selfPid && (act == "play" || act == "pause" || act == "seek" || act == "speed"))
        announceAction(byPid, by, act, act == "speed" ? speed : numberOf(j, "val", 0.0));
    m_remotePlayingKnown = m_remoteSpeedKnown = true;
    m_remotePlaying = playing;
    m_remoteSpeed = speed;

    if (playing && m_countdownAtMs > 0.0) {
        if (m_countdownAtMs - now > 1000.0)
            cancelCountdown(false);
        else
            m_countdownAtMs = 0.0; // it was about to happen anyway
    }
    if (!m_player)
        return;

    const bool asked = m_allowImmediateSeekUntil.time_since_epoch().count() != 0 &&
                       m_lastRemoteAt <= m_allowImmediateSeekUntil;
    if (playing) {
        const bool exact = hostNow.has_value();
        // A guess from before the clocks were compared is not worth averaging with.
        const bool better = exact && !m_hostHeadExact && m_hostHead.valid();
        if (act == "seek" || better)
            m_hostHead.reset();
        const bool jumped = m_hostHead.sample(position, now, speed) && !better;
        m_hostHeadExact = exact;
        if (m_localBuffering)
            return; // setLocalBuffering(false) catches up in one seek when the cache refills
        m_appliedPauseTime = -1.0;
        const bool wasPlaying = m_player->isPlaying();
        if (OverHereToo(*m_player, position)) {
            if (asked)
                m_allowImmediateSeekUntil = {};
            return;
        }
        if (!wasPlaying)
            m_player->play();
        if (m_player->duration() <= 0.0)
            return; // a live stream, or nothing loaded yet: there is no place to compare
        const double gap = std::abs(position - m_player->currentTime());
        if ((jumped || asked) && gap > (wasPlaying && !asked ? 0.35 : 0.2) && !m_player->isSeeking())
            jumpTo(position, speed);
        if (asked)
            m_allowImmediateSeekUntil = {};
        return;
    }

    m_hostHead.reset();
    m_myHead.reset();
    m_sync.resetCorrection();
    if (m_localBuffering)
        return;
    // The paused host repeats itself. A seek may land a little off target (or
    // still be loading); seeking again on every repeat would never settle.
    if (!asked && !m_player->isPlaying() && m_appliedPauseTime >= 0.0 &&
        std::abs(time - m_appliedPauseTime) < 0.001 &&
        (m_player->isSeeking() || std::abs(time - m_player->currentTime()) < 1.0)) {
        m_player->setSpeed(speed);
        return;
    }
    m_sync.applyState(SyncState{time, false, speed, seq}, asked);
    m_appliedPauseTime = time;
    if (asked)
        m_allowImmediateSeekUntil = {};
}

void SyncSession::jumpTo(double position, double speed) {
    m_sync.jump(position, speed, SteadyNowMs());
    m_myHead.reset();
}

// Keeps a guest of a 2.x host where the host is, a few times a second.
void SyncSession::steerGuest(double now) {
    if (!m_player || !m_hostHead.valid())
        return;
    if (!m_player->isPlaying() || m_player->isSeeking() || m_localBuffering ||
        m_stateBroadcastSuppressed || !m_signalingClient.isJoined() ||
        now - m_lastStateMs > kStateTooOldMs) {
        m_myHead.reset();
        m_sync.settle(m_hostHead.speed()); // or a line that is down would leave us 3 % too fast
        return;
    }
    m_myHead.sample(m_player->currentTime(), now, m_player->speed());
    if (now - m_lastSteerMs < kSteerMs)
        return;
    m_lastSteerMs = now;
    const double target = m_hostHead.at(now);
    const double duration = m_player->duration();
    if (duration <= 0.0 || target >= duration - 0.5)
        return;
    if (m_sync.steer(target, m_myHead.at(now), m_hostHead.speed(), now))
        m_myHead.reset();
}

// ---------------------------------------------------------------- the host's film

void SyncSession::setLocalMedia(const std::string& path, const std::string& title, int64_t size,
                                double duration, const std::string& hash) {
    m_localPath = path;
    m_localTitle = title;
    TruncateUtf8(m_localTitle, 300);
    if (size <= 0 || hash.empty()) { // the film was closed
        m_localPath.clear();
        m_localTitle.clear();
        m_currentShareUrl.clear();
        m_localFile = {};
        m_sent.valid = false;
        updateFilmOffer();
        updateFileVerification();
        sendFileInfoIfReady();
        return;
    }
    if (m_localFile.hash != hash) {
        m_sent.valid = false;
        releaseHold(false); // that wait was about the other film
        m_gaveUpOn.clear();
    }
    m_localFile = {size, duration, hash, true};
    updateFilmOffer();
    setLocalFileInfo(size, duration, hash);
}

// The same for the same film, so guests can go on reading after the host has restarted.
std::string SyncSession::streamId() const {
    if (!m_hostingSession || !m_options.letGuestsStreamFile || m_localPath.empty() ||
        !m_localFile.valid || m_localFile.hash.rfind("url:", 0) == 0)
        return {};
    const std::string text = m_localFile.hash + ":" + std::to_string(m_localFile.size);
    return Sha1Hex(std::vector<uint8_t>(text.begin(), text.end())).substr(0, 16);
}

void SyncSession::updateFilmOffer() {
    const std::string id = streamId();
    m_signalingServer.ranges().setFile(id, id.empty() ? std::string() : m_localPath,
                                       id.empty() ? 0 : m_localFile.size);
    if (id == m_offeredStream)
        return;
    m_offeredStream = id;
    sendFileInfoIfReady();
}

SyncSession::HostMedia SyncSession::hostMedia() const {
    if (!m_hostingSession)
        return m_hostMedia;
    if (!m_localFile.valid)
        return {};
    return {m_localTitle, m_offeredStream, m_localFile.size, m_localFile.duration};
}

std::shared_ptr<RemoteFile> SyncSession::openHostFile() const {
    return m_remoteSource ? m_remoteSource->open(m_hostMedia.streamId) : nullptr;
}

// ---------------------------------------------------------------- getting in

SyncSession::JoinTarget SyncSession::parseJoinText(const std::string& given) {
    JoinTarget target;
    const auto fail = [&](const char* sentence) {
        target = {};
        target.error = sentence;
        return target;
    };
    if (given.size() > 8192)
        return fail("That is too long to be a code or an invite.");
    std::string text = Trim(given);
    while (!text.empty() && std::string("\"'<>`").find(text.front()) != std::string::npos)
        text = Trim(text.substr(1));
    while (!text.empty() && std::string("\"'<>`").find(text.back()) != std::string::npos)
        text = Trim(text.substr(0, text.size() - 1));
    if (text.empty())
        return fail("Enter the code or link your friend sent you.");

    // A code, a 6-character one of a 1.x host, or a password as it was typed: 1.x hosts mind
    // the spaces in theirs.
    const auto setCode = [&](const std::string& typed) {
        const std::string normalized = NormalizeRoomCode(typed);
        target.code = LooksLikeRoomCode(normalized) ? normalized : Trim(typed);
        return normalized.size() == 8 && LooksLikeRoomCode(normalized);
    };

    const std::string lower = ToLower(text);
    size_t link = lower.find("syncplay:"); // possibly in the middle of a message
    if (link == std::string::npos && lower.find("code=") != std::string::npos)
        link = std::min(lower.find("https://"), lower.find("http://"));
    if (link != std::string::npos) {
        std::string query = text.substr(link, text.find_first_of(" \t\r\n<>\"", link) - link);
        const size_t question = query.find('?');
        query = question == std::string::npos ? std::string() : query.substr(question + 1);
        query = query.substr(0, query.find('#'));
        while (!query.empty() && query.back() == '/')
            query.pop_back();
        std::string code;
        for (size_t start = 0; start < query.size();) {
            const size_t end = std::min(query.find('&', start), query.size());
            const std::string pair = query.substr(start, end - start);
            start = end + 1;
            const size_t equals = pair.find('=');
            if (equals == std::string::npos)
                continue;
            const std::string key = ToLower(pair.substr(0, equals));
            const std::string value = urlDecode(pair.substr(equals + 1));
            if (key == "code") {
                code = value;
            } else if (key == "url" || key == "alt") {
                if (value.empty())
                    continue;
                if (!isRelayUrl(value))
                    return fail("This invite has an address that does not work. Ask for a new one.");
                if (target.addresses.size() < 8 &&
                    std::find(target.addresses.begin(), target.addresses.end(), value) == target.addresses.end())
                    target.addresses.push_back(value);
            } else if (key == "v") {
                target.requireV2 = value == "2";
            } else if (key == "net") {
                target.internet = value == "1";
            }
        }
        if (Trim(code).empty() || code.size() > 128)
            return fail("This invite has no code. Ask your friend to copy it again.");
        const bool whole = setCode(code);
        target.internet = whole && (target.internet || target.addresses.empty());
        return target;
    }

    // "192.168.1.5:49152 ABC123", in either order.
    std::vector<std::string> words;
    for (size_t start = 0; start < text.size();) {
        const size_t end = std::min(text.find_first_of(" \t\r\n", start), text.size());
        if (end > start)
            words.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    for (const size_t at : {size_t{0}, words.size() - 1}) {
        const std::string& word = words[at];
        const bool schemed = word.find("://") != std::string::npos;
        if (!schemed && !isBareAddress(word))
            continue;
        std::string address = schemed ? word : "ws://" + word;
        if (!isRelayUrl(address))
            return fail("That address cannot be used. It should look like 192.168.1.5:49152.");
        if (!schemed && word.find(':') == std::string::npos)
            address += ":49152";
        std::string code;
        for (size_t i = 0; i < words.size(); ++i)
            if (i != at)
                code += (code.empty() ? "" : " ") + words[i];
        if (code.empty())
            return fail("Add the room's code after the address.");
        if (code.size() > 128)
            return fail("That is too long to be a code or an invite.");
        target.addresses.push_back(address);
        setCode(code);
        return target;
    }

    if (text.size() > 128)
        return fail("That is too long to be a code or an invite.");
    target.internet = setCode(text); // passwords work on this network only: see startInternetRoad()
    return target;
}

void SyncSession::joinTarget(const JoinTarget& given) {
    const JoinTarget target = given; // may be a part of what leaving the last room clears
    if (!target.error.empty() || target.code.empty()) {
        endWithError(target.error.empty() ? "Enter the code or link your friend sent you." : target.error);
        m_errorReason = target.addresses.empty() ? "unknown_code" : "bad_url";
        return;
    }
    std::vector<SignalingClient::Road> roads;
    for (const std::string& address : target.addresses)
        roads.push_back({RoadKindOf(address), address, target.requireV2});
    if (target.internet && m_options.internet)
        roads.push_back({"internet", {}, true});
    beginJoin(std::move(roads), target.code, false);
}

void SyncSession::knock(const NearbyRoom& given) {
    const NearbyRoom room = given;
    beginJoin({{"lan", room.address, true}}, {}, true);
}

void SyncSession::beginJoin(std::vector<SignalingClient::Road> roads, const std::string& code, bool knock) {
    if (m_sessionActive || m_signalingServer.isRunning())
        disconnectSession();
    resetRoom();
    m_joinError.clear();
    m_errorReason.clear();
    m_signalingClient.setHostKey(std::string());
    m_hostingSession = false;
    m_sessionActive = true;
    m_sessionCode = code;
    m_joinCode = code;
    m_sync.setRole(SyncManager::Role::Guest);
    m_remoteSource = RemoteSource::create();
    m_signalingClient.setDataSink([source = std::weak_ptr<RemoteSource>(m_remoteSource)](const std::vector<uint8_t>& frame) {
        if (const auto to = source.lock())
            to->onData(frame);
    });
    m_signalingClient.setP2pOptions(p2pOptions());
    m_signalingClient.setKnock(knock);
    m_networkWatch.start([tasks = m_tasks, this] { tasks->push([this] { networkChanged(); }); });

    bool address = false;
    for (const auto& road : roads) {
        if (!road.url.empty() && !address)
            m_serverUrl = road.url;
        address = address || !road.url.empty();
    }
    if (!address) { // only a code: the room may well be next door
        m_browsingForJoin = true;
        m_joinSearchMs = SteadyNowMs();
        if (!m_browser)
            startLanDiscovery();
    }
    if (!roads.empty()) {
        m_signalingClient.connectByRoads(std::move(roads), code);
        if (!m_sessionActive)
            return; // unusable address, already reported
        m_signalingClient.joinSession(code, "guest", "relay");
        m_signalingClient.setKnock(knock);
    }
    updateStatus();
}

std::string SyncSession::via() const {
    return m_sessionActive && !m_hostingSession ? m_signalingClient.via() : std::string();
}

bool SyncSession::encrypted() const {
    if (!m_sessionActive)
        return false;
    if (!m_hostingSession)
        return m_signalingClient.encrypted();
    // 2.x guests always are, 1.x ones never.
    return m_relayGuestCount > 0 && std::all_of(m_roster.begin(), m_roster.end(),
                                                [](const RosterEntry& e) { return e.v2; });
}

std::string SyncSession::lastErrorReason() const { return m_errorReason; }

// ---------------------------------------------------------------- the host's roads

P2pOptions SyncSession::p2pOptions() {
    // What the library has taken cannot be overtaken any more, and by default it takes 1 MB:
    // a second of a slow uplink, in which no pause would get through.
    static std::once_flag once;
    std::call_once(once, [] {
        rtc::SctpSettings settings;
        settings.sendBufferSize = 256 * 1024;
        rtc::SetSctpSettings(settings);
    });
    P2pOptions options;
    if (m_options.testMode || TestMode()) {
        options.board = makeLocalRendezvous();
        options.bindAddress = "127.0.0.1";
    } else {
        options.stunServers = defaultStunServers();
        options.board = makePublicRendezvous();
    }
    return options;
}

void SyncSession::openRoads() {
    m_networkSeen.clear();
    for (const auto& address : m_signalingServer.lanAddresses())
        m_networkSeen += address + " ";
    m_signalingServer.allowKnocks(m_options.announceOnLan);
    m_networkWatch.start([tasks = m_tasks, this] { tasks->push([this] { networkChanged(); }); });
    startInternetRoad();
    startDirectRoad();
    updateAnnouncement();
    updateReach();
}

void SyncSession::closeRoads() {
    m_p2pHost.reset(); // waits for a guest that is being handed over
    m_internetState = "off";
    m_internetDetail.clear();
    if (std::exchange(m_directWanted, false))
        ReleasePortMapping();
    m_announcer.reset();
    m_announced.clear();
    m_reach.clear();
}

void SyncSession::startInternetRoad() {
    if (!m_options.internet) {
        m_p2pHost.reset();
        m_internetState = "off";
        return;
    }
    if (m_p2pHost)
        return;
    m_internetState = "working";
    m_internetDetail.clear();
    m_internetSinceMs = SteadyNowMs();
    const P2pOptions options = p2pOptions();
    // Only the code, never a password: whoever watches the public meeting servers could try
    // common words against what is said there, without the host ever noticing.
    m_p2pHost = std::make_unique<P2pHost>(NormalizeRoomCode(m_sessionCode), options);
    m_p2pHost->onGuest([this](std::shared_ptr<rtc::PeerConnection> peer,
                              std::shared_ptr<rtc::DataChannel> channel) {
        m_signalingServer.addChannel(std::move(channel), std::move(peer));
    });
    m_p2pHost->onStatus([tasks = m_tasks, this](P2pHost::Status status, std::string reason) {
        tasks->push([this, status, reason] {
            if (!m_p2pHost)
                return;
            m_internetState = status == P2pHost::Status::Ready    ? "ready"
                              : status == P2pHost::Status::Failed ? "failed"
                                                                  : "working";
            m_internetDetail = reason;
            updateReach();
        });
    });
    m_p2pHost->start();
}

void SyncSession::startDirectRoad() {
    const bool wanted = m_options.internet && !m_options.testMode && !TestMode();
    if (wanted == m_directWanted)
        return;
    m_directWanted = wanted;
    if (wanted)
        RequestPortMapping(m_signalingServer.port(), m_signalingServer.lanAddresses());
    else
        ReleasePortMapping();
}

void SyncSession::updateReach() {
    if (!m_hostingSession)
        return;
    std::vector<Reach> now;
    now.push_back({"lan", !m_options.announceOnLan ? "off" : m_signalingServer.serverUrl().empty() ? "failed" : "ready", ""});
    Reach direct{"direct", "off", ""};
    if (m_directWanted) {
        const PortMappingStatus status = GetPortMappingStatus();
        switch (status.state) {
        case PortMappingStatus::State::Mapped:
            direct.state = status.externalIp.empty() ? "failed" : "ready";
            break;
        case PortMappingStatus::State::SharedAddress:
            direct.state = "failed";
            direct.detail = "cgnat";
            break;
        case PortMappingStatus::State::Failed:
            direct.state = "failed";
            direct.detail = status.routerFound ? "refused" : "no_upnp";
            break;
        default:
            direct.state = "working";
        }
    }
    now.push_back(direct);
    // The first name lookup after a pause can take 11 s, and the road is fine afterwards.
    const bool early = m_internetState == "failed" && SteadyNowMs() - m_internetSinceMs < 20000.0;
    now.push_back({"internet", early ? "working" : m_internetState,
                   m_internetState == "failed" && !early ? m_internetDetail : ""});
    const bool same = std::equal(now.begin(), now.end(), m_reach.begin(), m_reach.end(),
                                 [](const Reach& a, const Reach& b) {
                                     return a.state == b.state && a.detail == b.detail;
                                 });
    m_reach = std::move(now);
    if (!same && m_eventsV2.reach)
        m_eventsV2.reach();
}

std::vector<SyncSession::Reach> SyncSession::reach() const { return m_reach; }

void SyncSession::retryRoads() {
    if (!m_hostingSession)
        return;
    if (m_internetState == "failed") {
        m_p2pHost.reset();
        startInternetRoad();
    }
    if (m_directWanted)
        RequestPortMapping(m_signalingServer.port(), m_signalingServer.lanAddresses());
    m_announcer.reset();
    m_announced.clear();
    m_serverUrl = m_signalingServer.serverUrl();
    updateAnnouncement();
    updateReach();
}

void SyncSession::updateAnnouncement() {
    if (!m_hostingSession || !m_options.announceOnLan) {
        m_announcer.reset();
        m_announced.clear();
        return;
    }
    if (m_roomId.empty())
        m_roomId = PidFromKey(m_selfKey + "room"); // not the pid itself: anyone can read this one
    LanRoom room;
    room.id = m_roomId;
    room.name = selfName() + "'s room";
    room.title = m_options.mediaTitle.empty() ? m_localTitle : m_options.mediaTitle;
    room.people = 1 + m_relayGuestCount;
    const std::string all = room.name + "\n" + room.title + "\n" + std::to_string(room.people);
    if (all == m_announced)
        return;
    m_announced = all;
    if (m_announcer) {
        m_announcer->update(room);
        return;
    }
    m_announcer = std::make_unique<LanAnnouncer>();
    if (!m_announcer->start(room, m_signalingServer.port(), m_options.testMode || TestMode()))
        LogWarn("session") << "The room cannot be announced on this network" << std::endl;
}

void SyncSession::startLanDiscovery() {
    if (m_browser) {
        m_browsing = true;
        return;
    }
    m_browsing = !m_browsingForJoin;
    m_browser = std::make_unique<LanBrowser>();
    const bool started = m_browser->start(m_options.testMode || TestMode(), [tasks = m_tasks, this] {
        tasks->push([this] {
            if (m_browsing && m_eventsV2.nearby)
                m_eventsV2.nearby();
        });
    });
    if (!started)
        LogWarn("session") << "Rooms on this network cannot be found" << std::endl;
}

void SyncSession::stopLanDiscovery() {
    m_browsing = false;
    if (!m_browsingForJoin)
        m_browser.reset();
}

std::vector<SyncSession::NearbyRoom> SyncSession::nearbyRooms() const {
    std::vector<NearbyRoom> out;
    if (!m_browser || !m_browsing)
        return out;
    for (const LanRoom& room : m_browser->rooms())
        if (room.id != m_roomId && isRelayUrl(room.address))
            out.push_back({room.id, room.name, room.title, room.address, room.people, true});
    return out;
}

std::string SyncSession::displayCode() const { return DisplayRoomCode(m_sessionCode); }

void SyncSession::newCode() {
    if (!m_hostingSession)
        return;
    const std::string code = m_signalingServer.changeCode(m_sessionCode, !m_passwordWorks);
    if (code.empty())
        return;
    m_sessionCode = code;
    m_p2pHost.reset();
    startInternetRoad();
    updateReach();
    updateStatus();
}

std::string SyncSession::inviteLink() const {
    if (!m_hostingSession || m_sessionCode.empty())
        return {};
    // 1.x reads `code` and `url` and ignores the rest.
    std::string link = "syncplay://join?code=" + urlEncode(m_sessionCode) + "&v=2";
    if (!m_serverUrl.empty())
        link += "&url=" + urlEncode(m_serverUrl);
    if (m_directWanted) {
        const PortMappingStatus direct = GetPortMappingStatus();
        if (direct.state == PortMappingStatus::State::Mapped && !direct.externalIp.empty())
            link += "&alt=" + urlEncode("ws://" + direct.externalIp + ":" + std::to_string(direct.externalPort));
    }
    if (m_options.internet)
        link += "&net=1";
    return link;
}

std::string SyncSession::inviteLink1x(bool internet) const {
    if (!m_hostingSession || m_sessionCode.empty())
        return {};
    std::string url = m_serverUrl;
    if (internet) {
        const PortMappingStatus direct = GetPortMappingStatus();
        if (!m_directWanted || direct.state != PortMappingStatus::State::Mapped || direct.externalIp.empty())
            return {};
        url = "ws://" + direct.externalIp + ":" + std::to_string(direct.externalPort);
    }
    return "syncplay://join?code=" + urlEncode(m_sessionCode) + "&url=" + urlEncode(url);
}
