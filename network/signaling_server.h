#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <rtc/rtc.hpp>
#include <nlohmann/json_fwd.hpp>

#include "../core/rate_limit.h"
#include "../core/task_queue.h"
#include "link.h"
#include "range_server.h"

// The room itself. Runs inside the host's app and passes messages between everyone in it,
// whatever road they came by. Everything that decides something runs in pumpEvents(); network
// threads only parse, answer pings and pass voice and film data on.
class SignalingServer {
public:
    struct NetworkInterface {
        std::string name;
        std::string address;
    };

    SignalingServer();
    ~SignalingServer();

    bool start(uint16_t port = 0);
    void stop();
    void sayGoodbye(); // before stop(), when the room is closed for good

    // `wanted`: reopen a room under its old code, if that is a proper code.
    std::string createSession(const std::string& wanted = std::string());
    bool addAlias(const std::string& alias, const std::string& targetCode);
    // Gives the room a new code; the old one stops working. People inside stay and 2.x ones are
    // told the new code, so they can still come back after a drop.
    // onlyCode: passwords stop working too, so a removed person cannot come back with one.
    std::string changeCode(const std::string& oldCode, bool onlyCode = false);
    // Secret handed only to this process's own host client. Without it a peer
    // cannot join as "host", so knowing the code is not enough to take over.
    std::string hostKey(const std::string& code) const;
    // Largest amount of shared-file data still waiting for any one peer.
    size_t shareBacklogBytes(bool all = false) const;
    bool isRunning() const;
    uint16_t port() const;
    std::string serverUrl() const;
    // Every private address of this PC a guest on the network might reach, best first.
    std::vector<std::string> lanAddresses() const;
    std::vector<NetworkInterface> interfaces() const;
    std::string preferredInterface() const;
    void setPreferredInterface(const std::string& address);

    // A guest that came over the internet. Any thread.
    void addChannel(std::shared_ptr<rtc::Channel> channel,
                    std::shared_ptr<rtc::PeerConnection> keepAlive);

    // Someone on this network who asked to come in without the code.
    struct KnockInfo {
        std::string pid;
        std::string name;
    };
    void allowKnocks(bool allow);
    std::vector<KnockInfo> knocks() const;
    void answerKnock(const std::string& pid, bool allow);
    void setKnocksChanged(std::function<void()> cb) { m_knocksChanged = std::move(cb); }

    // Sends that person away for as long as this room exists.
    void removePeer(const std::string& pid);
    // Whether guests may control playback; told to everyone, for their buttons.
    void setGuestControl(bool allowed);
    RangeServer& ranges() { return *m_ranges; }

    void pumpEvents();
    void setWake(std::function<void()> wake) { m_events.setWake(std::move(wake)); }

private:
    struct Away {
        std::string pid, key, name;
        double sinceMs = 0.0;
    };
    struct Session {
        std::shared_ptr<Link> host;
        std::vector<std::string> codes;
        std::vector<std::shared_ptr<Link>> guests;
        std::string hostKey;
        std::vector<Away> away;                 // dropped a moment ago, may come back
        std::unordered_set<std::string> banned; // pids
    };

    struct PeerInfo {
        std::shared_ptr<Link> link;
        std::string code;
        std::string role;
        // Display nickname sent with `join`; empty for peers that predate it.
        std::string name;
        std::string pid;    // everyone gets one; 2.x peers keep theirs across reconnects
        std::string pidKey; // proves that a returning pid is the same person
        bool v2 = false;
        bool knocking = false;
        bool inCall = false;
        bool muted = false;
        std::string presence; // last messages of these kinds, for newcomers
        std::string call;
        double sinceMs = 0.0;
        uint64_t shareGiven = 0, shareLeft = 0; // bytes of shared files queued for them, and really sent
        double stuckSince = 0.0;                // since when nothing of them has left
        // We asked this sender to hold its file until slower peers catch up.
        bool sharePaused = false;
        RateLimit chatRate, presenceRate, controlRate, shareRate;
    };

    // What network threads may look at.
    struct Fast {
        struct Entry {
            std::weak_ptr<Link> link;
            std::array<uint8_t, 8> pid{};
            bool host = false;
            bool inCall = false;
            RateLimit voiceRate;
        };
        struct WrongCodes {
            int count = 0;
            std::chrono::steady_clock::time_point last{};
        };
        std::mutex mutex;
        std::unordered_map<Link*, std::weak_ptr<Link>> links; // all, also before they join
        std::unordered_map<Link*, Entry> peers;               // 2.x peers in the room
        std::unordered_set<Link*> inside;                     // everyone who has joined, 1.x too
        std::vector<std::string> secrets;                     // that open the encrypted channel
        // Wrong codes per remote address, so codes and short passwords cannot be
        // found by trying them all.
        std::unordered_map<std::string, WrongCodes> wrongCodes;
        std::unordered_map<Link*, std::string> trying; // address of those proving a code right now
    };

    void accept(std::shared_ptr<rtc::Channel> channel,
                std::shared_ptr<rtc::PeerConnection> keepAlive);
    struct Waiting { std::atomic<int> messages{0}; };
    void onLinkText(const std::shared_ptr<Link>& link, std::string text, const std::shared_ptr<Waiting>& waiting);
    void onLinkBinary(const std::shared_ptr<Link>& link, std::vector<uint8_t> data);
    void onLinkClosed(Link* link, const std::string& reason);
    void onMessage(const std::shared_ptr<Link>& link, nlohmann::json& message);
    void handleMessage(const std::shared_ptr<Link>& link, nlohmann::json& message);
    void handleJoin(const std::shared_ptr<Link>& link, const nlohmann::json& message);
    void admit(const std::shared_ptr<Link>& link, const std::string& code, const std::string& role);
    void relayV2(PeerInfo& from, const std::shared_ptr<Session>& session, const std::string& type,
                 const nlohmann::json& message);
    void refuse(const std::shared_ptr<Link>& link, const char* reason);
    void leaveSession(Link* link, const std::string& code);
    bool guessingBlocked(const std::string& address);
    void recordWrongCode(const std::string& address);
    void updateSecrets();
    void updateFast();
    void sweep(double nowMs);

    // To everyone in the room except `except`; v2Only skips 1.x peers.
    void broadcast(const Session& session, const Link* except, Link::Lane lane,
                   const std::string& payload, bool v2Only = false);
    void queueShare(const std::shared_ptr<Link>& link, const std::string& payload);
    void setSharePaused(PeerInfo& sender, bool paused);

    std::string generateCode() const;
    void sendPeerUpdate(const std::shared_ptr<Session>& session);

    std::unique_ptr<rtc::WebSocketServer> m_server;
    std::unordered_map<std::string, std::shared_ptr<Session>> m_sessions;
    std::unordered_map<Link*, PeerInfo> m_peers;
    std::shared_ptr<Fast> m_fast = std::make_shared<Fast>();
    std::shared_ptr<RangeServer> m_ranges = std::make_shared<RangeServer>();
    uint16_t m_port = 0;
    std::string m_preferredAddress;
    bool m_allowKnocks = false;
    bool m_guestControl = true;
    double m_lastSweepMs = 0.0;
    std::function<void()> m_knocksChanged;

    TaskQueue m_events;
};
