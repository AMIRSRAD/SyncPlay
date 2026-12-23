#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <rtc/websocket.hpp>
#include <rtc/websocketserver.hpp>

#include "../core/task_queue.h"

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

    std::string createSession();
    bool addAlias(const std::string& alias, const std::string& targetCode);
    // Secret handed only to this process's own host client. Without it a peer
    // cannot join as "host", so knowing the code is not enough to take over.
    std::string hostKey(const std::string& code) const;
    // Largest amount of shared-file data still waiting for any one peer.
    size_t shareBacklogBytes() const;
    bool isRunning() const;
    uint16_t port() const;
    std::string serverUrl() const;
    std::vector<NetworkInterface> interfaces() const;
    std::string preferredInterface() const;
    void setPreferredInterface(const std::string& address);

    void pumpEvents();

private:
    struct Session {
        std::shared_ptr<rtc::WebSocket> host;
        std::vector<std::string> codes;
        std::vector<std::shared_ptr<rtc::WebSocket>> guests;
        std::string mode;
        std::string hostKey;
    };

    struct PeerInfo {
        std::string code;
        std::string role;
        // Display nickname sent with `join`; empty for peers that predate it.
        std::string name;
        std::shared_ptr<rtc::WebSocket> socket;
        // File chunks wait here and are fed to the socket a little at a time, so
        // playback state and chat never queue behind a large transfer.
        std::deque<std::string> shareQueue;
        size_t shareQueuedBytes = 0;
        // We asked this sender to hold its file until slower peers catch up.
        bool sharePaused = false;
    };

    void onClientConnected(const std::shared_ptr<rtc::WebSocket>& socket);
    void onSocketDisconnected(rtc::WebSocket* socket);
    void onTextMessage(rtc::WebSocket* socket, const std::string& message);
    void handleTextMessage(rtc::WebSocket* socket, const std::string& message);
    void leaveSession(rtc::WebSocket* socket, const std::string& code);
    bool guessingBlocked(const std::string& address);
    void recordWrongCode(const std::string& address);
    void queueShare(rtc::WebSocket* socket, const std::string& payload);
    void flushShareQueues();
    void setSharePaused(PeerInfo& sender, bool paused);

    std::string generateCode() const;
    std::string resolveLocalAddress() const;
    void sendPeerUpdate(const std::shared_ptr<Session>& session);

    std::unique_ptr<rtc::WebSocketServer> m_server;
    std::unordered_map<std::string, std::shared_ptr<Session>> m_sessions;
    std::unordered_map<rtc::WebSocket*, PeerInfo> m_peers;
    // Wrong codes per remote address, so codes and short passwords cannot be
    // found by trying them all.
    struct WrongCodes {
        int count = 0;
        std::chrono::steady_clock::time_point last{};
    };
    std::unordered_map<std::string, WrongCodes> m_wrongCodes;
    uint16_t m_port = 0;
    std::string m_preferredAddress;

    TaskQueue m_events;
};
