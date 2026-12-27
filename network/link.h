#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <rtc/rtc.hpp>

#include "secure_channel.h"

// Milliseconds on the steady clock. The host's value is "server time" in the protocol.
double SteadyNowMs();

// One connection to one peer, whatever carries it: a WebSocket or a WebRTC data channel. Adds
// encryption, send order and splitting of large messages, so nothing above it cares about the
// road. Sending works from any thread and never blocks.
class Link : public std::enable_shared_from_this<Link> {
public:
    // What goes first when the network is slower than we are. Range and Share wait here, not in
    // the socket, so playback state never queues behind a film.
    enum class Lane : uint8_t { Control, Voice, Chat, Range, Share };

    // From network threads, one at a time. After detach() returns none is running or will come.
    struct Handlers {
        std::function<void()> ready;                         // messages may flow
        std::function<void(std::string)> text;
        std::function<void(std::vector<uint8_t>)> binary;
        std::function<void(std::string reason)> closed;      // once; reason is "" for a plain
                                                             // close, else machine-readable
        // The socket has room again. Comes from a thread shared by all links, even after
        // detach(): it must own what it uses.
        std::function<void()> drained;
    };

    explicit Link(std::shared_ptr<rtc::Channel> channel,
                  std::shared_ptr<rtc::PeerConnection> keepAlive = nullptr);
    ~Link();
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;

    // One of these before start(), or neither for a plain connection.
    // Host: answers a guest that asks for encryption; a 1.x guest never does and stays plain.
    // The codes are asked for when the guest speaks; an empty list refuses it.
    void secureAsHost(std::function<std::vector<std::string>()> codes);
    // Guest: asks for encryption. Unless `required`, a host that shows it is 1.x is used plain.
    void secureAsGuest(std::string code, bool required);

    void start(Handlers handlers);
    // After start(), for a channel that was handed over open: it may have closed just before.
    void checkClosed();
    void detach();
    void close();
    // Guest, while connecting: notices hosts that never answer. Cheap.
    void poll();

    bool send(Lane lane, std::string text);
    bool sendBinary(Lane lane, std::vector<uint8_t> data);
    // Continues with bulk data left over because one call only sends so much.
    void flush() { pump(kPumpBudget); }

    bool isOpen() const;
    bool encrypted() const;      // by us, or by the data channel itself
    bool isDataChannel() const { return m_dataChannel; }
    int codeIndex() const;       // host: which code opened it, -1 when plain
    std::string remoteAddress() const; // "address:port", or empty
    // The peer can put split messages together (every 2.x peer).
    void setSplitting(bool on) { m_splitting.store(on); }

    size_t queuedBytes(Lane lane) const;
    size_t bufferedAmount() const; // everything not yet handed to the system
    double lastHeardMs() const { return m_lastHeard.load(std::memory_order_relaxed); }
    void touch() { m_lastHeard.store(SteadyNowMs(), std::memory_order_relaxed); }

private:
    struct Frame {
        bool text = true;
        std::vector<uint8_t> data;
    };

    void onOpen();
    void onText(std::string text);
    void onBinary(rtc::binary data);
    void deliver(bool text, std::vector<uint8_t> data);
    void onPiece(std::vector<uint8_t> data);
    void becomeReady();
    void finish(const std::string& reason);
    bool enqueue(Lane lane, Frame frame);
    void pump(size_t budget);
    bool nextFrame(rtc::message_variant& out, size_t& size, size_t& budget);
    rtc::message_variant wrap(Frame frame);
    void rawText(const std::string& text);

    static constexpr int kLanes = 5;
    static constexpr size_t kPumpBudget = 1024 * 1024; // no thread is kept busy sending for long
    std::shared_ptr<rtc::Channel> m_channel;
    std::shared_ptr<rtc::PeerConnection> m_keepAlive;
    const bool m_dataChannel;

    std::recursive_mutex m_callbackMutex;
    // Shared, so that closing from inside a handler does not destroy the one that is running.
    std::shared_ptr<const Handlers> m_handlers = std::make_shared<Handlers>();
    std::function<void()> m_drained; // set once, before the channel is started

    mutable std::mutex m_mutex; // the lanes, the pump and sealing
    std::array<std::deque<Frame>, kLanes> m_lanes;
    std::array<size_t, kLanes> m_queued{};
    bool m_pumping = false;
    bool m_pumpAgain = false;

    // Handshake: only the network thread and poll() touch these, under m_callbackMutex.
    std::shared_ptr<SecureChannel> m_secure; // set before the first sealed frame
    std::function<std::vector<std::string>()> m_hostCodes;
    std::string m_guestCode;
    bool m_wantSecure = false;
    bool m_secureRequired = false;
    std::atomic<double> m_openedAt{0.0};

    std::array<std::vector<uint8_t>, kLanes> m_partial; // received pieces, per lane
    std::array<bool, kLanes> m_partialOpen{};

    std::atomic<bool> m_sealed{false};
    std::atomic<bool> m_ready{false};
    std::atomic<bool> m_closed{false};
    std::atomic<bool> m_splitting{false};
    std::atomic<bool> m_drainPosted{false};
    std::atomic<double> m_lastHeard{0.0};
};
