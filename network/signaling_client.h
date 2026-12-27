#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json_fwd.hpp>

#include "../core/task_queue.h"
#include "../sync/timing.h"
#include "link.h"
#include "p2p_link.h"

// One person's connection to a room. Tries every road it was given at the same time, keeps the
// first that lets it in, and finds its way back after a drop. Callbacks run in pumpEvents().
class SignalingClient {
public:
    struct Road {
        std::string kind;       // "lan" | "direct" | "internet"
        std::string url;        // ws:// address; empty for "internet"
        bool requireV2 = false; // never go on without encryption
        bool guess = false;     // seen on this network; may well be somebody else's room
    };
    using SimpleCallback = std::function<void()>;
    using RelayStateCallback = std::function<void(double time, bool playing, double speed,
                                                  uint64_t seq, double hostLatency)>;
    using RelayFileCallback = std::function<void(int64_t size, double duration, const std::string& hash)>;
    // sender/id are empty on messages from peers running an older build; the
    // receiver then falls back to parsing the legacy "nick: text" form.
    using RelayChatCallback = std::function<void(const std::string& sender,
                                                 const std::string& text,
                                                 const std::string& id)>;
    using RelayReactionCallback = std::function<void(const std::string& emoji)>;
    // A peer's stream cache ran dry (active=true) or recovered (active=false).
    using RelayBufferingCallback = std::function<void(const std::string& sender, bool active)>;
    // repeat: sent again for a newcomer, not a new choice by the host.
    using RelayOpenUrlCallback = std::function<void(const std::string& url, bool repeat)>;
    using RelayIntentCallback = std::function<void(const std::string& action, double value)>;
    // guestNames/hostName come from the server roster; entries are empty for
    // peers whose client predates nicknames in `join`.
    using PeerUpdateCallback = std::function<void(bool hostOnline, int guestCount,
                                                  const std::vector<std::string>& guestNames,
                                                  const std::string& hostName)>;
    using RelayVoiceFrameCallback = std::function<void(const std::vector<uint8_t>& data)>;
    using ShareMetaCallback = std::function<void(const std::string& id,
                                                 const std::string& name,
                                                 int64_t size,
                                                 int totalChunks,
                                                 const std::string& sender)>;
    using ShareChunkCallback = std::function<void(const std::string& id,
                                                  int index,
                                                  const std::vector<uint8_t>& data)>;
    using ShareDoneCallback = std::function<void(const std::string& id,
                                                 const std::string& sha1)>;

    SignalingClient();
    ~SignalingClient();

    // One plain connection, as in 1.x. Our own host client uses this too.
    void connectToServer(const std::string& url);
    // Races these roads; `secret` (code or password, "" for a knock) proves both sides to each
    // other. Asks for encryption, and goes without it only with a 1.x host.
    void connectByRoads(std::vector<Road> roads, const std::string& secret);
    // Another way in turned up while connecting, e.g. a room found on this network.
    void addRoad(const Road& road);
    // How to reach the meeting servers; without a board there is no internet road.
    void setP2pOptions(P2pOptions options) { m_p2pOptions = std::move(options); }
    // The network is not the same any more: check now whether we are still connected.
    void checkConnection();
    // HTTP proxy for the WebSocket connection ("" = direct). Loopback targets
    // always connect directly, so hosting a local relay keeps working.
    void setProxy(const std::string& url);
    void disconnect();
    void resetSession();
    void joinSession(const std::string& code, const std::string& role, const std::string& mode = std::string());
    void sendRelayVoiceStart();
    void sendRelayVoiceStop();
    void sendRelayVoiceFrame(const std::vector<uint8_t>& data);
    void sendRelayState(double time, bool playing, double speed, uint64_t seq,
                        double latencySeconds = 0.0);
    // Round-trip-time probe to the relay server (echoed back as "pong").
    void sendPing();
    // Smoothed RTT to the relay server in seconds; 0 until the first pong.
    double rttSeconds() const;
    void sendRelayFile(int64_t size, double duration, const std::string& hash);
    void sendRelayChat(const std::string& sender, const std::string& text,
                       const std::string& id);
    void sendRelayReaction(const std::string& emoji);
    void sendRelayBuffering(const std::string& sender, bool active);
    // Display name announced in `join` and echoed back in the peer roster.
    // Setting it while joined re-announces so peers see the new name.
    void setDisplayName(const std::string& name);
    void sendRelayOpenUrl(const std::string& url, bool repeat = false);
    void sendRelayIntent(const std::string& action, double value);
    void sendShareMeta(const std::string& id, const std::string& name, int64_t size, int totalChunks, const std::string& sender);
    void sendShareChunk(const std::string& id, int index, const std::vector<uint8_t>& data);
    void sendShareDone(const std::string& id, const std::string& sha1 = std::string());

    std::string connectionState() const;
    bool isConnected() const;
    bool isJoined() const;
    std::string sessionCode() const;

    void setConnectionStateCallback(SimpleCallback cb);
    void setRelayVoiceStartCallback(SimpleCallback cb);
    void setRelayVoiceStopCallback(SimpleCallback cb);
    void setRelayVoiceFrameCallback(RelayVoiceFrameCallback cb);
    void setRelayStateCallback(RelayStateCallback cb);
    void setRelayFileCallback(RelayFileCallback cb);
    void setRelayChatCallback(RelayChatCallback cb);
    void setRelayReactionCallback(RelayReactionCallback cb);
    void setRelayBufferingCallback(RelayBufferingCallback cb);
    void setRelayOpenUrlCallback(RelayOpenUrlCallback cb);
    void setRelayIntentCallback(RelayIntentCallback cb);
    void setPeerUpdateCallback(PeerUpdateCallback cb);
    void setShareMetaCallback(ShareMetaCallback cb);
    void setShareChunkCallback(ShareChunkCallback cb);
    void setShareDoneCallback(ShareDoneCallback cb);

    // Relay refused our join ("unknown_code", "not_host").
    using JoinErrorCallback = std::function<void(const std::string& reason)>;
    void setJoinErrorCallback(JoinErrorCallback cb);
    // Proves to our own relay that we are its host; empty when joining others.
    void setHostKey(const std::string& key);
    // Who we are across reconnects: the public id and the secret it is made from.
    void setIdentity(const std::string& pid, const std::string& key);
    void setKnock(bool knock) { m_knock = knock; }

    // Any 2.x message. `offline`: keep it for after a reconnect instead of dropping it.
    bool sendMessage(const nlohmann::json& message, Link::Lane lane, bool offline = false);
    bool sendBinary(Link::Lane lane, std::vector<uint8_t> data);
    bool sendPayload(Link::Lane lane, std::string json) { return m_joined && m_link && m_link->send(lane, std::move(json)); }
    // Sees every message before the callbacks above; returns true when it dealt with it.
    using MessageCallback = std::function<bool(const std::string& type, const nlohmann::json& message)>;
    void setMessageCallback(MessageCallback cb) { m_messageCb = std::move(cb); }
    void setVoiceCallback(std::function<void(const std::vector<uint8_t>& frame)> cb) { m_voiceCb = std::move(cb); }
    // Film data, straight from the network thread. Set once, before connecting.
    void setDataSink(std::function<void(const std::vector<uint8_t>& frame)> sink) { m_dataSink = std::move(sink); }

    // The host's clock in milliseconds, once measured (2.x hosts).
    std::optional<double> hostClockMs() const { return m_clock->theirs(SteadyNowMs()); }
    std::shared_ptr<Link> link() const { return m_joined ? m_link : nullptr; }
    const std::string& via() const { return m_via; } // kind of the road in use
    bool encrypted() const { return m_joined && m_link && m_link->encrypted(); }
    // Why the last attempt failed: "unreachable", "bad_address", "unknown_code", "removed", ...
    const std::string& failReason() const { return m_failReason; }
    // Waiting for the host to answer our knock.
    bool waitingAtDoor() const { return m_waitingAtDoor; }
    bool busy() const { return !m_attempts.empty() || m_reconnectPending; }
    void setWake(std::function<void()> wake) { m_events.setWake(std::move(wake)); }
    // The relay asked us to hold file chunks until slower peers catch up.
    bool sharePaused() const;
    // Bytes handed to the socket but not yet sent.
    size_t bufferedAmount() const;

    void pumpEvents();

private:
    // One road being tried.
    struct Attempt {
        uint64_t id = 0;
        Road road;
        std::shared_ptr<Link> link;
        std::unique_ptr<P2pGuest> dialer;
        double startAtMs = 0.0; // the internet road starts a little later, to spare the servers
        double joinMs = 0.0;
        bool started = false;
        bool ready = false;
        bool joinSent = false;
    };

    void startAttempts();
    void startAttempt(Attempt& attempt);
    void startLink(uint64_t id, const std::shared_ptr<Link>& link);
    void addAttempt(const Road& road, double delayMs);
    void onReady(uint64_t id);
    void onLost(uint64_t id, const std::string& reason);
    void onText(uint64_t id, const std::string& type, const nlohmann::json& message);
    void onJoined(uint64_t id);
    void onJoinError(uint64_t id, const std::string& reason);
    void roundFailed();
    void clearAttempts(uint64_t except = 0);
    void maintain();
    void dispatch(const std::string& type, const nlohmann::json& message);

    void setConnectionState(const std::string& state);
    bool sendJoin(const std::shared_ptr<Link>& link);
    void tryJoin();
    bool queueOrSend(const nlohmann::json& message, Link::Lane lane);
    bool sendNow(const nlohmann::json& message, Link::Lane lane);
    void flushPending();

    std::vector<Road> m_roads;
    std::string m_secret;
    std::vector<std::unique_ptr<Attempt>> m_attempts;
    uint64_t m_nextAttempt = 0;
    uint64_t m_current = 0;            // the attempt we joined on, or are joining on
    std::shared_ptr<Link> m_link;      // its connection
    std::string m_via;
    std::string m_failReason;
    P2pOptions m_p2pOptions;

    std::string m_connectionState;
    std::string m_sessionCode;
    std::string m_role;
    std::string m_mode;
    std::string m_displayName;
    std::string m_hostKey;
    std::string m_pid, m_pidKey;
    std::string m_proxyUrl;
    bool m_knock = false;
    bool m_waitingAtDoor = false;
    bool m_joined = false;
    struct Pending { Link::Lane lane; std::string payload; };
    std::vector<Pending> m_pendingOutgoing;
    size_t m_pendingBytes = 0;

    std::shared_ptr<ClockSync> m_clock = std::make_shared<ClockSync>();
    bool m_sharePaused = false;
    bool m_hostIsV2 = false;
    double m_checkStartMs = 0.0; // 0 = no check under way
    double m_nextPingMs = 0.0;
    int m_quickPings = 0;        // the first few come fast, to know the clock soon
    double m_lastPumpMs = 0.0;

    // Auto-rejoin: after an unexpected disconnect mid-session, reconnect with
    // exponential backoff and re-issue the last join. Cleared by disconnect().
    bool m_autoRejoin = false;
    int m_joinTriesLeft = 0; // counts only while we were never let in; 0 = no limit
    bool m_reconnectPending = false;
    std::chrono::steady_clock::time_point m_reconnectAt{};
    std::chrono::milliseconds m_reconnectBackoff{1000};

    MessageCallback m_messageCb;
    std::function<void(const std::vector<uint8_t>&)> m_voiceCb;
    std::function<void(const std::vector<uint8_t>&)> m_dataSink;
    SimpleCallback m_connectionStateCb;
    SimpleCallback m_relayVoiceStartCb;
    SimpleCallback m_relayVoiceStopCb;
    RelayVoiceFrameCallback m_relayVoiceFrameCb;
    RelayStateCallback m_relayStateCb;
    RelayFileCallback m_relayFileCb;
    RelayChatCallback m_relayChatCb;
    RelayReactionCallback m_relayReactionCb;
    RelayBufferingCallback m_relayBufferingCb;
    RelayOpenUrlCallback m_relayOpenUrlCb;
    RelayIntentCallback m_relayIntentCb;
    PeerUpdateCallback m_peerUpdateCb;
    ShareMetaCallback m_shareMetaCb;
    ShareChunkCallback m_shareChunkCb;
    ShareDoneCallback m_shareDoneCb;
    JoinErrorCallback m_joinErrorCb;

    TaskQueue m_events;
};
