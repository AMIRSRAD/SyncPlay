#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "../core/network_watch.h"
#include "../core/playback_controller.h"
#include "../core/serial_worker.h"
#include "../core/task_queue.h"
#include "../sync/sync_manager.h"
#include "../sync/sync_state.h"
#include "../sync/timing.h"
#include "../network/lan_discovery.h"
#include "../network/p2p_link.h"
#include "../network/remote_source.h"
#include "../network/signaling_client.h"
#include "../network/signaling_server.h"

class RemoteFile;

class SyncSession {
public:
    explicit SyncSession(PlaybackController* player);
    ~SyncSession();

    void setNickname(const std::string& nickname);
    // HTTP proxy for the signaling connection ("" = direct).
    void setNetworkProxy(const std::string& url);
    void setSignalingPort(int port);
    void setSessionPassword(const std::string& password);
    void setSelectedInterfaceAddress(const std::string& address);
    void setLocalFileInfo(int64_t size, double duration, const std::string& hash);
    void setAllowGuestControl(bool enabled);

    void startHostSession();
    void joinSession(const std::string& url, const std::string& code);
    void disconnectSession();
    void endSession(); // the same, but a host tells the guests that the room is gone for good

    void tick();
    void notifyLocalAction();
    void sendControlIntent(const std::string& action, double value);
    void requestPlay();
    void requestPause();
    void requestSeek(double time);
    void requestSeekDelta(double delta);
    void requestSpeed(double speed);
    // outId (optional) receives the generated message id.
    bool sendChatMessage(const std::string& message, std::string* outId = nullptr);
    // Ephemeral emoji reaction, relayed to every peer in the session.
    bool sendReaction(const std::string& emoji);
    // Host shares a network stream URL with the session; guests get a consent
    // prompt via the open-url callback. Remembered and re-sent to late joiners.
    void shareOpenUrl(const std::string& url);
    // Host only: while true, periodic/explicit state broadcasts are dropped.
    // Used during a stream reload, when mpv briefly reports position 0 and a
    // broadcast would yank every guest back to the start of the video.
    void setStateBroadcastSuppressed(bool suppressed);
    // Guest only: re-apply the newest host state (extrapolated forward if the
    // host was playing) with an immediate seek. Returns false when no state
    // has been received yet. Used right after (re)loading a shared stream so
    // the guest lands on the host's position instead of 0:00.
    bool resyncToLastKnownState();
    // Edge-triggered from mpv's paused-for-cache each frame. Tells peers we
    // are buffering, and (guest) holds off drift corrections while starved —
    // hard-seeking a dry cache just flushes it and re-buffers. One clean
    // catch-up runs when the cache recovers.
    void setLocalBuffering(bool buffering);
    // Nicknames of peers currently buffering (for the status pill).
    const std::vector<std::string>& bufferingPeers() const;
    bool sendSharedFile(const std::string& path, std::string* outShareId = nullptr);
    // Incoming files are received into a temp folder and only reach Downloads
    // once the user says yes.
    struct ShareOffer {
        std::string id;
        std::string name;
        std::string sender;
        int64_t size = 0;
        std::string pid; // who sends it; empty in rooms of 1.x hosts
    };
    std::vector<ShareOffer> pendingShareOffers() const;
    void acceptShare(const std::string& id);
    // Into a folder of our own (never one named by a peer), e.g. pictures shown in the chat.
    // The file name is still cleaned and made unique. Empty = Downloads.
    void acceptShare(const std::string& id, const std::string& toFolder);
    void declineShare(const std::string& id);

    bool fileVerified() const;
    std::string fileVerificationMessage() const;
    std::vector<std::string> interfaceLabels() const;
    std::vector<std::string> interfaceAddresses() const;

    bool isHost() const;
    bool sessionActive() const;
    bool transportConnected() const;
    int guestCount() const;
    bool hostOnline() const;
    std::string transportState() const;
    double syncDriftSeconds() const;
    std::string signalingState() const;
    std::string sessionCode() const;
    // Port our own server listens on; 0 when not hosting.
    uint16_t hostPort() const;
    std::string serverUrl() const;
    std::string statusText() const;
    std::string hintText() const;

    // sender/id are empty for legacy peers and internal FILE| notices; the
    // receiver falls back to parsing "nick: text" out of `text` in that case.
    using ChatCallback = std::function<void(const std::string& sender,
                                            const std::string& text,
                                            const std::string& id)>;
    using ReactionCallback = std::function<void(const std::string&)>;
    using OpenUrlCallback = std::function<void(const std::string&)>;
    using ActionCallback = std::function<void(const std::string&)>;
    using StatusCallback = std::function<void()>;
    using ShareProgressCallback = std::function<void(const std::string& id,
                                                     const std::string& name,
                                                     const std::string& sender,
                                                     const std::string& path,
                                                     int64_t size,
                                                     int64_t transferred,
                                                     bool outgoing,
                                                     bool done,
                                                     bool failed)>;

    void setChatCallback(ChatCallback cb);
    void setReactionCallback(ReactionCallback cb);
    void setOpenUrlCallback(OpenUrlCallback cb);
    void setActionCallback(ActionCallback cb);
    void setStatusCallback(StatusCallback cb);
    void setShareProgressCallback(ShareProgressCallback cb);

    // ===== 2.0 additions (docs/v2/SESSION-CORE.md). All callbacks run inside tick(). =====

    struct RosterEntry {
        std::string pid;       // of 1.x peers too (made up by the host's server); empty only
                               // in rooms of 1.x hosts, which tell us names but no ids
        std::string name;
        bool host = false;
        bool self = false;
        bool v2 = false;
        bool away = false;     // dropped, may return
        bool ready = false;
        bool buffering = false;
        bool inCall = false;
        bool muted = false;
        std::string file;      // "same" | "different" | "missing" | "opening" | "stream" | ""
        double time = -1.0;    // their position, seconds; -1 unknown
        int pingMs = -1;
    };
    struct ChatMessage {
        std::string id, pid, sender, text;
        double film = -1.0;
        std::string replyId, replySender, replyText;
        std::string imageShareId; // the picture arrives as this share
    };
    struct Reach {             // one road into the room, for the host's screen
        std::string kind;      // "lan" | "direct" | "internet"
        std::string state;     // "off" | "working" | "ready" | "failed"
        std::string detail;    // machine-readable reason: "no_upnp", "cgnat", "blocked", "refused", ...
    };
    struct NearbyRoom { std::string id, name, title, address; int people = 0; bool v2 = true; };
    struct Knock { std::string pid, name; };
    struct SessionOptions {    // read when hosting/joining, and applied live when changed
        bool internet = true;
        bool announceOnLan = true;
        bool waitForEveryone = false;
        bool letGuestsStreamFile = true;
        bool testMode = false; // loopback only: no STUN, UPnP, broadcast or meeting servers
        std::string mediaTitle;
    };
    void setOptions(const SessionOptions& options);
    // The next startHostSession() reopens the room with this 8-character code (and the port
    // from setSignalingPort when it is free), so guests find it again after an app restart.
    void setResumeCode(const std::string& code);
    // May guests play, pause and seek? Host: its own setting. Guest: the host's last word,
    // true while unknown.
    bool guestControlAllowed() const;

    // The app may call tick() rarely when nothing happens: it needs calling again after
    // msUntilTick() at the latest, or as soon as `wake` fires (any thread, once per tick()).
    void setWake(std::function<void()> wake);
    int msUntilTick() const;
    // Wi-Fi to cable, sleep and wake: checks the connection now and races all roads again if it
    // is gone. Noticed without this too, but later.
    void networkChanged();

    // Any form the user may have: code, password, invite link, address + code.
    struct JoinTarget {
        std::string code;                   // normalised
        std::vector<std::string> addresses; // ws:// roads to try; may be empty
        bool internet = false;              // may also be reached through the meeting servers
        bool requireV2 = false;
        std::string error;                  // sentence; set when the text cannot be used
    };
    static JoinTarget parseJoinText(const std::string& text);
    void joinTarget(const JoinTarget& target);
    void knock(const NearbyRoom& room);
    std::string inviteLink() const;         // every road the host has right now
    // For a friend who still has SyncPlay 1.x: one address, ours on this network or on the
    // internet (needs the "direct" road). Empty when there is none.
    std::string inviteLink1x(bool internet) const;
    bool passwordWorks() const { return m_passwordWorks; }
    std::string displayCode() const;        // "K7M2-QX4P"
    void newCode();
    std::vector<Reach> reach() const;
    void retryRoads();
    std::string via() const;                // guest: "lan" | "direct" | "internet"
    bool encrypted() const;
    std::string lastErrorReason() const;    // machine-readable, next to hintText()

    const std::string& selfPid() const;
    std::vector<RosterEntry> roster() const;
    void removePeer(const std::string& pid);
    std::vector<Knock> pendingKnocks() const;
    void answerKnock(const std::string& pid, bool allow);

    bool sendChat(const ChatMessage& message); // id is filled in when empty
    void sendChatReaction(const std::string& messageId, const std::string& emoji, bool on);
    void sendTyping(bool on);
    void sendSeen(const std::string& messageId);
    void setPresence(bool ready, const std::string& file);
    void startCountdown(int seconds);
    void sendCall(bool on, bool muted);
    // frame: 2 bytes sequence number (big endian), then Opus. On the wire: 'V', 8 bytes pid
    // (stamped by the server), then this. Dropped while offline.
    void sendVoice(const std::vector<uint8_t>& frame);
    // Calls with a 1.x peer: relay_voice_start / relay_voice_stop, and relay_voice_frame
    // (s16 48 kHz mono). Dropped, never queued, while offline.
    void sendLegacyCall(bool on);
    void sendLegacyVoice(const std::vector<uint8_t>& pcm);

    // The file being played, so guests can compare it and (if allowed) stream it.
    void setLocalMedia(const std::string& path, const std::string& title, int64_t size,
                       double duration, const std::string& hash);
    struct HostMedia { std::string title, streamId; int64_t size = 0; double duration = 0.0; };
    HostMedia hostMedia() const;
    // Same as openRemoteFile(hostMedia().streamId), for this session only.
    std::shared_ptr<RemoteFile> openHostFile() const;

    void startLanDiscovery();
    void stopLanDiscovery();
    std::vector<NearbyRoom> nearbyRooms() const;

    struct Events {
        std::function<void()> roster;                 // roster(), voice/ready/buffering flags
        std::function<void()> reach;
        std::function<void()> nearby;
        std::function<void()> knocks;
        std::function<void(const ChatMessage&)> chat; // replaces ChatCallback for all peers
        std::function<void(const std::string& id, const std::string& emoji, bool on,
                           const std::string& pid)> chatReaction;
        std::function<void(const std::string& pid, bool on)> typing;
        std::function<void(const std::string& pid, const std::string& messageId)> seen;
        std::function<void(const std::string& pid, const std::string& emoji)> reaction;
        // Someone else changed playback: action "play" | "pause" | "seek" | "speed". The name is
        // empty when nobody can tell who it was (a 1.x host with several guests).
        std::function<void(const std::string& name, const std::string& action, double value)> action;
        std::function<void(double secondsLeft)> countdown; // once; 0 = cancelled
        // frame: 2 bytes sequence number (big endian), then Opus, as in sendVoice().
        std::function<void(const std::string& pid, const std::vector<uint8_t>& frame)> voice;
        std::function<void(bool on)> legacyCall; // a 1.x peer started / stopped its call
        // s16 48 kHz mono from a 1.x peer. While this is set the session never opens a sound
        // device itself; the app's own voice engine does all audio.
        std::function<void(const std::vector<uint8_t>& pcm)> legacyVoice;
        std::function<void()> hostMedia;
        // Playback holds for someone whose film is loading, for so many seconds more at most;
        // 0 seconds = gave up waiting for them and carried on. "" = no longer waiting.
        std::function<void(const std::string& name, int seconds)> waitingFor;
    };
    void setEvents(Events events);

private:
    // Who did something, for the message "Sara paused".
    struct Attribution {
        std::string pid, name, act;
        double value = 0.0;
        double untilMs = 0.0;
        explicit operator bool() const { return !act.empty(); }
    };

    // sync_session_v2.cpp
    bool onMessage(const std::string& type, const nlohmann::json& message);
    void onStateV2(const nlohmann::json& message);
    void onRosterV2(const nlohmann::json& message);
    void onChatV2(const nlohmann::json& message);
    void onCountdown(const nlohmann::json& message);
    void onVoiceFrame(const std::vector<uint8_t>& frame);
    void resetV2();
    void tickV2(double nowMs);
    void steerGuest(double nowMs);
    void holdForOthers(double nowMs);
    void releaseHold(bool play);
    void sendPresence(bool force);
    void sendState(const Attribution& who);
    Attribution describeLocalAction();
    void announceAction(const std::string& pid, const std::string& name, const std::string& action,
                        double value);
    void jumpTo(double position, double speed);
    void resetRoom();
    void cancelCountdown(bool tellOthers);
    std::string nameOf(const std::string& pid) const;
    std::string selfName() const;
    bool nothingLoaded() const;
    void markRoster() { m_rosterDirty = true; }
    // One other person, 1.x style: the only case in which 1.x peers accept a call.
    bool legacyCallPossible() const;
    void beginJoin(std::vector<SignalingClient::Road> roads, const std::string& code, bool knock);
    void failJoin(const std::string& reason);
    P2pOptions p2pOptions();
    void openRoads();
    void closeRoads();
    void startInternetRoad();
    void startDirectRoad();
    void updateReach();
    void updateAnnouncement();
    void applyHostOptions();
    void updateFilmOffer();
    std::string streamId() const;

    Events m_eventsV2;
    SessionOptions m_options;
    std::string m_selfPid, m_selfKey;
    std::string m_localPath;
    std::string m_localTitle;
    std::string m_errorReason;
    std::string m_resumeCode;
    struct Wake {
        std::mutex mutex;
        std::function<void()> fn;
        void fire() {
            // Under the lock: once setWake() has returned, the old one is not running any more.
            std::lock_guard lock(mutex);
            if (fn)
                fn();
        }
    };
    std::shared_ptr<Wake> m_wake = std::make_shared<Wake>();
    // From our own helper threads, run in tick(). Shared: a disk job may outlive the session.
    std::shared_ptr<TaskQueue> m_tasks = std::make_shared<TaskQueue>();

    // People
    std::vector<RosterEntry> m_roster; // from a 2.x host; without us in rooms of 1.x hosts
    bool m_rosterFromHost = false;     // the host is 2.x and lists everyone with their ids
    bool m_rosterDirty = false;
    bool m_guestControl = true;        // guest: the host's last word
    std::string m_hostName;
    bool m_legacyCallOn = false;
    bool m_selfReady = false, m_selfInCall = false, m_selfMuted = false;
    std::string m_selfFile;
    double m_lastPresenceMs = 0.0;
    std::string m_lastPresence;
    uint64_t m_chatCounter = 0;
    std::string m_sharePid; // sender of the share_meta being handled

    // Playback
    Playhead m_hostHead{1.5, 0.5};  // where the host is; guest side
    Playhead m_myHead{0.4, 0.35};   // where our own player is
    double m_lastSteerMs = 0.0;
    bool m_hostHeadExact = false;   // measured with the host's clock, not guessed
    double m_lastStateMs = 0.0;
    struct Sent { bool valid = false, playing = false; double time = 0.0, atMs = 0.0, speed = 1.0; } m_sent;
    Attribution m_pendingSeek;
    std::string m_askedAction;      // what we ourselves asked of the host, and until when
    double m_askedUntilMs = 0.0;
    double m_selfBufferingSince = 0.0;
    bool m_stalled = false;         // host: our own film is loading; others wait
    std::unordered_map<std::string, double> m_bufferingSince; // host: pid -> when
    std::unordered_map<std::string, double> m_waitedSince;
    std::unordered_set<std::string> m_gaveUpOn;
    bool m_holding = false;
    double m_holdSinceMs = 0.0, m_lastHoldEventMs = 0.0;
    bool m_toldWaiting = false;     // guest: waitingFor() is showing
    double m_countdownAtMs = 0.0;   // our clock; 0 = none
    double m_countdownFrom = 0.0;

    // The host's film
    HostMedia m_hostMedia;
    std::shared_ptr<RemoteSource> m_remoteSource;
    std::string m_offeredStream;    // host: the id guests can read now
    bool m_filmAnnounced = false;   // host: guests know of a film

    // Roads
    std::unique_ptr<P2pHost> m_p2pHost; // friends elsewhere find the room by its code
    std::string m_internetState = "off", m_internetDetail;
    double m_internetSinceMs = 0.0;
    bool m_directWanted = false;
    std::vector<Reach> m_reach;
    std::unique_ptr<LanAnnouncer> m_announcer;
    std::string m_announced;
    std::string m_roomId;
    std::unique_ptr<LanBrowser> m_browser;
    bool m_browsing = false;        // for the list on the join page
    bool m_browsingForJoin = false; // for a code typed without an address
    std::string m_joinCode;
    double m_joinSearchMs = 0.0;    // when we began to look for it on this network; 0 = not
    std::vector<Knock> m_knocks;
    NetworkWatch m_networkWatch;
    double m_networkChangedMs = 0.0; // 0 = nothing to do
    std::string m_networkSeen;       // our addresses when the roads were opened
    bool m_wokeUp = false;
    double m_lastSlowTickMs = 0.0;
    double m_lastTickMs = 0.0;

    void onRelayState(double time, bool playing, double speed, uint64_t seq, double hostLatency);
    void onRelayPeerUpdate(bool hostOnline, int guestCount,
                           const std::vector<std::string>& guestNames,
                           const std::string& hostName);
    void onConnectionStateChanged();
    void onRelayIntent(const std::string& action, double value);
    void onRelayBuffering(const std::string& sender, bool active);
    void onRelayVoiceStartReceived();
    void onRelayVoiceStopReceived();
    void onRelayVoiceFrameReceived(const std::vector<uint8_t>& data);
    void onRelayFileReceived(int64_t size, double duration, const std::string& hash);
    void onShareMetaReceived(const std::string& id, const std::string& name, int64_t size, int totalChunks, const std::string& sender);
    void onShareChunkReceived(const std::string& id, int index, std::string base64);
    void onShareDoneReceived(const std::string& id, const std::string& sha1);
    void readAhead(const std::string& id);
    // Sends one chunk; false when there is nothing to send right now.
    bool onShareSendTick();
    void failIncomingShare(const std::string& id);
    void finishIncomingShare(const std::string& id);
    void onShareFinished(const std::string& id, bool good);
    void onShareMoved(const std::string& id, const std::string& path);
    void reportShares();
    void dropStalledShares();
    void clearIncomingShares();
    void onJoinRejected(const std::string& reason);
    // Leave, and keep the reason on screen.
    void endWithError(const std::string& message);

    void dispatchChat(const std::string& sender, const std::string& text,
                      const std::string& id);
    void dispatchAction(const std::string& message);
    void dispatchStatus();
    void updateStatus();
    void sendStateNow();
    void applyControlIntent(const std::string& action, double value,
                            const std::string& pid = std::string());
    void notifyRemoteStateChange(bool playing, double speed);
    std::string formatBytes(int64_t bytes) const;
    void updateFileVerification();
    void sendFileInfoIfReady();

    struct FileInfo {
        int64_t size = 0;
        double duration = 0.0;
        std::string hash;
        bool valid = false;
    };

    // The disk side of a transfer; only m_disk's thread touches it after creation.
    struct IncomingFile;
    struct OutgoingFile;

    struct IncomingShare {
        std::shared_ptr<IncomingFile> file;
        std::filesystem::path tempPath;
        std::string name;
        std::string sender;
        int64_t size = 0;
        int64_t received = 0;  // last told to the UI
        int totalChunks = 0;
        std::string pid;
        std::string folder;    // where it goes once accepted; empty = Downloads
        uint64_t order = 0;    // arrival order, so prompts appear in sequence
        bool accepted = false; // the user agreed to keep it
        bool complete = false; // fully received and verified
        bool moving = false;   // on its way to the folder
        std::chrono::steady_clock::time_point lastActivity{};
    };

    struct OutgoingShare {
        std::shared_ptr<OutgoingFile> file;
        // Read ahead by the disk thread: messages ready to go, and how much file each holds.
        std::deque<std::pair<std::string, int64_t>> ready;
        bool reading = false;
        bool ended = false;  // everything has been read
        bool failed = false;
        std::string id;
        std::string name;
        std::string sender;
        int64_t size = 0;
        int64_t sent = 0;
        int totalChunks = 0;
    };

    PlaybackController* m_player = nullptr;
    SyncManager m_sync;

    SignalingServer m_signalingServer;
    SignalingClient m_signalingClient;

    bool m_hostingSession = false;
    bool m_sessionActive = false;

    std::string m_sessionCode;
    std::string m_serverUrl;
    std::string m_sessionPassword;
    bool m_passwordWorks = false; // in the open room, until somebody who may know it is removed
    std::string m_selectedInterfaceAddress;
    std::string m_nickname;
    int m_signalingPort = 49152;

    FileInfo m_localFile;
    FileInfo m_remoteFile;
    bool m_fileVerified = false;
    std::string m_fileVerificationMessage;
    bool m_allowGuestControl = true;

    std::unordered_map<std::string, IncomingShare> m_incomingShares;
    std::unordered_map<std::string, OutgoingShare> m_outgoingShares;
    std::deque<std::string> m_outgoingQueue;
    SerialWorker m_disk;
    bool m_shareSendActive = false;
    uint64_t m_shareOrder = 0;
    // Small chunks: a state message can only ever wait behind a few of these.
    int m_shareChunkSize = 32 * 1024;
    int64_t m_shareMaxBytes = 2LL * 1024 * 1024 * 1024;

    bool m_relayHostOnline = false;
    int m_relayGuestCount = 0;
    bool m_stateBroadcastSuppressed = false;
    bool m_localBuffering = false;
    std::vector<std::string> m_bufferingPeers;
    // Last roster seen, diffed to announce who joined/left by name.
    std::vector<std::string> m_peerNames;
    bool m_peerNamesKnown = false;
    uint64_t m_localStateSeq = 0;
    uint64_t m_lastRemoteSeq = 0;
    double m_lastRemoteTime = 0.0;
    // Guest: position of the paused state we last applied; negative = none.
    double m_appliedPauseTime = -1.0;
    std::chrono::steady_clock::time_point m_lastRemoteAt{};
    bool m_remotePlayingKnown = false;
    bool m_remotePlaying = false;
    bool m_remoteSpeedKnown = false;
    double m_remoteSpeed = 0.0;

    std::chrono::steady_clock::time_point m_lastSend{};
    std::chrono::milliseconds m_sendInterval{1000};
    std::chrono::milliseconds m_pausedSendInterval{5000};
    std::chrono::steady_clock::time_point m_allowImmediateSeekUntil{};
    std::chrono::milliseconds m_allowImmediateSeekWindow{1500};

    std::string m_statusText;
    std::string m_hintText;
    // Why the last join was refused; shown until the next attempt.
    std::string m_joinError;

    // Network URL currently shared with the session (host side); re-sent to
    // guests that join later. Cleared when a local file takes over.
    std::string m_currentShareUrl;
    // Guest: the last stream the host offered us in this session.
    std::string m_offeredUrl;

    ChatCallback m_chatCallback;
    ReactionCallback m_reactionCallback;
    OpenUrlCallback m_openUrlCallback;
    ActionCallback m_actionCallback;
    StatusCallback m_statusCallback;
    ShareProgressCallback m_shareProgressCallback;
};
