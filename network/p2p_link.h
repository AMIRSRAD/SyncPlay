#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <rtc/rtc.hpp>

#include "rendezvous.h"

// Direct connections through home routers: WebRTC data channels, set up over a Rendezvous.
// All callbacks may come from any thread. Destroying an object cancels everything it started.
//
// Set the callbacks before start(). They come one at a time from the object's own thread.
// Destroying the object waits for a running callback, unless it is done from that callback, so
// hold no lock the callback needs. Connections already handed over are the receiver's: they
// live on after the object is gone.
//
// A handed-over channel may already hold messages, which arrive as soon as onMessage is set, and
// may already be closed: check isClosed() after setting onClosed. Sending throws once the other
// side has left. To hang up, close the channel and let go of both pointers.
struct P2pOptions {
    std::vector<std::string> stunServers; // "stun:host:port"; empty = local addresses only (tests)
    std::shared_ptr<Rendezvous> board;    // empty = makePublicRendezvous()
    // Guest: gives up after this long without progress, about twice this long in all.
    // Host: drops a guest who has not got through by then.
    int timeoutMs = 20000;
    // Use only this local address. With SYNCPLAY_TEST=1 it is always 127.0.0.1, and only STUN
    // servers on 127.0.0.1 are asked.
    std::string bindAddress;
    int maxGuestsPerMinute = 30;          // host: new people, not repeats of one request
};

// Largest message a SyncPlay peer accepts on the channel. channel->maxMessageSize() is what the
// two really agreed on: use that, and split anything larger. Messages do not interleave, so
// small ones (64 KB) keep chat and playback quick while a file is moving.
inline constexpr size_t kP2pMaxMessageSize = 1024 * 1024;

// Host side: listens for guests who know the code and hands over open channels.
class P2pHost {
public:
    enum class Status { Connecting, Ready, Failed };
    P2pHost(std::string roomCode, P2pOptions options); // same spelling of the code on both sides
    ~P2pHost();
    // Ready: guests can find the room. Failed ("no_board"): no meeting server can be reached;
    // it keeps trying and reports Ready when one can.
    void onStatus(std::function<void(Status, std::string reason)> cb);
    // The channel is open, reliable and ordered. Keep `peer` alive as long as the channel.
    void onGuest(std::function<void(std::shared_ptr<rtc::PeerConnection> peer,
                                    std::shared_ptr<rtc::DataChannel> channel)> cb);
    void start();
private:
    struct Impl;
    std::shared_ptr<Impl> m;
};

class P2pGuest {
public:
    P2pGuest(std::string roomCode, P2pOptions options);
    ~P2pGuest();
    void onOpen(std::function<void(std::shared_ptr<rtc::PeerConnection> peer,
                                   std::shared_ptr<rtc::DataChannel> channel)> cb);
    // reason: "no_board" (meeting servers unreachable), "no_host" (nobody answered),
    // "blocked" (both routers refuse a direct connection)
    // Called at most once, and never after onOpen.
    void onFailed(std::function<void(std::string reason)> cb);
    void start();
private:
    struct Impl;
    std::shared_ptr<Impl> m;
};

std::vector<std::string> defaultStunServers();
// Asks one server and waits up to 1.5 s for its answer (plus the name lookup). For diagnostics.
bool stunServerAnswers(const std::string& server);
