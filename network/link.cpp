#include "link.h"

#include <algorithm>
#include <cstring>

#include "../core/logging.h"
#include "worker_loop.h"

namespace {
// Film and file data handed to the socket at most this far ahead. Small enough that a state
// message waits a moment at worst on a slow uplink; refilled as soon as it drains.
constexpr size_t kWindow = 64 * 1024;
constexpr size_t kMaxPiece = 60 * 1024;      // of a split message, before encryption
constexpr size_t kMaxWhole = 1024 * 1024;    // largest message put together from pieces
constexpr size_t kMaxVoiceQueued = 10;       // 200 ms; older sound is worthless
constexpr double kPlainAfterMs = 1500;       // silence of a host that may be 1.x
constexpr double kSecureTimeoutMs = 8000;

// Splitting: 'F', flags, data.
constexpr uint8_t kFirst = 1, kLast = 2, kText = 4;

// The library reports "the socket has room again" while it holds that connection's send lock, so
// sending from there fails and loses the message. One thread for all links sends on instead.
WorkerLoop& sender() {
    static WorkerLoop loop;
    return loop;
}

// {"type":"ping",...} however it is spaced.
bool isType(const std::string& text, const char* type) {
    if (text.size() > 512)
        return false;
    const std::string wanted = std::string("\"") + type + "\"";
    return text.find("\"type\"") != std::string::npos && text.find(wanted) != std::string::npos;
}
} // namespace

double SteadyNowMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

Link::Link(std::shared_ptr<rtc::Channel> channel, std::shared_ptr<rtc::PeerConnection> keepAlive)
        : m_channel(std::move(channel)),
          m_keepAlive(std::move(keepAlive)),
          m_dataChannel(std::dynamic_pointer_cast<rtc::DataChannel>(m_channel) != nullptr) {
    m_splitting = m_dataChannel; // only 2.x peers come this way
    touch();
}

Link::~Link() {
    m_channel->resetCallbacks();
    m_channel->close();
    if (m_keepAlive)
        m_keepAlive->close();
}

void Link::secureAsHost(std::function<std::vector<std::string>()> codes) {
    if (!m_dataChannel)
        m_hostCodes = std::move(codes);
}

void Link::secureAsGuest(std::string code, bool required) {
    if (m_dataChannel)
        return; // already encrypted, and checked against the code when it was set up
    m_guestCode = std::move(code);
    m_wantSecure = true;
    m_secureRequired = required;
}

void Link::start(Handlers handlers) {
    {
        std::lock_guard lock(m_callbackMutex);
        m_drained = handlers.drained;
        m_handlers = std::make_shared<Handlers>(std::move(handlers));
    }
    const std::weak_ptr<Link> weak = weak_from_this();
    m_channel->setBufferedAmountLowThreshold(kWindow / 2);
    m_channel->onBufferedAmountLow([weak] {
        const auto self = weak.lock();
        if (!self || self->m_drainPosted.exchange(true))
            return;
        sender().post([weak] {
            const auto self = weak.lock();
            if (!self)
                return;
            self->m_drainPosted = false;
            self->pump(kPumpBudget);
            if (self->m_drained)
                self->m_drained();
        });
    });
    m_channel->onClosed([weak] {
        if (const auto self = weak.lock())
            self->finish({});
    });
    m_channel->onError([weak](std::string error) {
        if (const auto self = weak.lock()) {
            LogWarn("link") << "Connection error: " << error << std::endl;
            self->finish({});
        }
    });
    m_channel->onOpen([weak] {
        if (const auto self = weak.lock())
            self->onOpen();
    });
    if (m_channel->isOpen())
        onOpen();
    // Last: messages that already arrived are delivered from inside this call.
    m_channel->onMessage(
        [weak](rtc::binary data) {
            if (const auto self = weak.lock())
                self->onBinary(std::move(data));
        },
        [weak](std::string text) {
            if (const auto self = weak.lock())
                self->onText(std::move(text));
        });
}

void Link::checkClosed() {
    if (m_channel->isClosed())
        finish({});
}

void Link::detach() {
    std::lock_guard lock(m_callbackMutex);
    m_handlers = std::make_shared<Handlers>();
}

void Link::close() {
    m_closed = true;
    m_channel->close();
}

bool Link::isOpen() const { return !m_closed && m_channel->isOpen(); }
bool Link::encrypted() const { return m_dataChannel || m_sealed; }

int Link::codeIndex() const {
    std::lock_guard lock(m_mutex);
    return m_secure ? m_secure->codeIndex() : -1;
}

std::string Link::remoteAddress() const {
    if (const auto socket = std::dynamic_pointer_cast<rtc::WebSocket>(m_channel))
        return socket->remoteAddress().value_or(std::string());
    return {};
}

void Link::onOpen() {
    std::lock_guard lock(m_callbackMutex);
    if (m_openedAt.load() != 0.0)
        return;
    m_openedAt = SteadyNowMs();
    m_lastHeard = m_openedAt.load();
    if (!m_wantSecure) {
        becomeReady();
        return;
    }
    const auto secure = std::make_shared<SecureChannel>(SecureChannel::Role::Guest, m_guestCode);
    const auto hello = secure->firstMessage();
    if (!hello) {
        finish("bad_message");
        return;
    }
    {
        std::lock_guard inner(m_mutex);
        m_secure = secure;
    }
    rawText(*hello);
    // A 1.x host ignores the hello but echoes this, so it is recognised at once instead of
    // after a pause. A 2.x host has answered the hello by then.
    rawText("{\"type\":\"ping\",\"t\":0}");
}

void Link::poll() {
    if (m_ready || m_closed || m_openedAt.load() == 0.0)
        return;
    std::lock_guard lock(m_callbackMutex);
    if (m_ready || m_closed || !m_wantSecure)
        return;
    const double waited = SteadyNowMs() - m_openedAt.load();
    if (!m_secureRequired && waited > kPlainAfterMs && m_lastHeard.load() <= m_openedAt.load()) {
        LogInfo("link") << "No answer to hello; continuing without encryption" << std::endl;
        m_wantSecure = false;
        {
            std::lock_guard inner(m_mutex);
            m_secure.reset();
        }
        becomeReady();
    } else if (waited > kSecureTimeoutMs) {
        finish("no_answer");
    }
}

void Link::becomeReady() {
    if (m_ready.exchange(true))
        return;
    const auto handlers = m_handlers;
    if (handlers->ready)
        handlers->ready();
    pump(kPumpBudget);
}

void Link::finish(const std::string& reason) {
    std::lock_guard lock(m_callbackMutex);
    m_closed = true;
    const auto handlers = m_handlers;
    m_handlers = std::make_shared<Handlers>();
    if (handlers->closed)
        handlers->closed(reason);
    if (!reason.empty())
        m_channel->close();
}

void Link::onText(std::string text) {
    std::lock_guard lock(m_callbackMutex);
    if (m_closed || text.empty())
        return;
    if (m_sealed) {
        // Everything is encrypted from here on; plain text can only be somebody else's.
        finish("tampered");
        return;
    }
    std::shared_ptr<SecureChannel> secure;
    {
        std::lock_guard inner(m_mutex);
        secure = m_secure;
    }
    if (!secure && m_hostCodes && SecureChannel::looksLikeHello(text)) {
        std::vector<std::string> codes = m_hostCodes();
        m_hostCodes = nullptr;
        if (codes.empty()) {
            rawText("{\"type\":\"join_error\",\"reason\":\"too_many_attempts\"}");
            finish("refused");
            return;
        }
        secure = std::make_shared<SecureChannel>(SecureChannel::Role::Host, std::move(codes));
        std::lock_guard inner(m_mutex);
        m_secure = secure;
    }
    if (!secure) {
        touch();
        m_hostCodes = nullptr; // a guest that talks plainly first stays plain
        const auto handlers = m_handlers;
        if (handlers->text)
            handlers->text(std::move(text));
        return;
    }

    // Handshake.
    if (isType(text, "ping"))
        return;
    if (isType(text, "pong")) {
        if (m_wantSecure && !m_secureRequired &&
            m_lastHeard.load() <= m_openedAt.load()) {
            LogInfo("link") << "The host is 1.x; continuing without encryption" << std::endl;
            touch();
            m_wantSecure = false;
            {
                std::lock_guard inner(m_mutex);
                m_secure.reset();
            }
            becomeReady();
        }
        return;
    }
    if (isType(text, "join_error")) { // refused before the handshake
        touch();
        finish(text.find("too_many_attempts") != std::string::npos ? "too_many_attempts"
                                                                    : "refused");
        return;
    }
    touch();
    const auto answer = secure->onHandshake(text);
    if (answer)
        rawText(*answer);
    if (secure->state() == SecureChannel::State::Failed) {
        finish(secure->failure());
        return;
    }
    if (secure->state() == SecureChannel::State::Ready) {
        m_sealed = true;
        m_splitting = true;
        m_wantSecure = false;
        if (!m_ready)
            becomeReady();
        else
            pump(kPumpBudget);
    }
}

void Link::onBinary(rtc::binary data) {
    std::lock_guard lock(m_callbackMutex);
    if (m_closed || data.empty())
        return;
    touch();
    if (m_sealed) {
        uint8_t kind = 0;
        auto plain = m_secure->open(data.data(), data.size(), kind);
        if (!plain) {
            finish("tampered");
            return;
        }
        deliver(kind == 0, std::move(*plain));
        return;
    }
    if (m_wantSecure || m_secure) { // nothing but the handshake may come before the encryption
        finish("tampered");
        return;
    }
    std::vector<uint8_t> bytes(data.size());
    std::memcpy(bytes.data(), data.data(), data.size());
    deliver(false, std::move(bytes));
}

void Link::deliver(bool text, std::vector<uint8_t> data) {
    if (data.empty())
        return;
    const auto handlers = m_handlers;
    if (text) {
        if (handlers->text)
            handlers->text(std::string(data.begin(), data.end()));
    } else if (data[0] == 'F') {
        onPiece(std::move(data));
    } else if (handlers->binary) {
        handlers->binary(std::move(data));
    }
}

void Link::onPiece(std::vector<uint8_t> data) {
    if (data.size() < 3)
        return;
    const uint8_t flags = data[1];
    const size_t lane = flags >> 4;
    if (lane >= kLanes)
        return;
    std::vector<uint8_t>& whole = m_partial[lane];
    if (flags & kFirst) {
        whole.clear();
        m_partialOpen[lane] = true;
    }
    if (!m_partialOpen[lane])
        return;
    if (whole.size() + data.size() > kMaxWhole) {
        m_partialOpen[lane] = false;
        whole = {};
        return;
    }
    whole.insert(whole.end(), data.begin() + 2, data.end());
    if (!(flags & kLast))
        return;
    m_partialOpen[lane] = false;
    std::vector<uint8_t> done = std::move(whole);
    whole = {};
    if (!done.empty() && ((flags & kText) || done[0] != 'F'))
        deliver((flags & kText) != 0, std::move(done));
}

bool Link::send(Lane lane, std::string text) {
    return enqueue(lane, Frame{true, std::vector<uint8_t>(text.begin(), text.end())});
}

bool Link::sendBinary(Lane lane, std::vector<uint8_t> data) {
    return enqueue(lane, Frame{false, std::move(data)});
}

bool Link::enqueue(Lane lane, Frame frame) {
    if (frame.data.empty() || !isOpen())
        return false;
    {
        std::lock_guard lock(m_mutex);
        const size_t index = static_cast<size_t>(lane);
        std::deque<Frame>& queue = m_lanes[index];
        if (lane == Lane::Voice && queue.size() >= kMaxVoiceQueued) {
            m_queued[index] -= queue.front().data.size();
            queue.pop_front();
        }
        m_queued[index] += frame.data.size();
        const size_t limit = std::clamp<size_t>(m_channel->maxMessageSize(), 1024, kMaxPiece + 64) - 64;
        if (m_splitting && frame.data.size() > limit) {
            for (size_t at = 0; at < frame.data.size(); at += limit) {
                const size_t n = std::min(limit, frame.data.size() - at);
                Frame piece{false, {}};
                piece.data.reserve(n + 2);
                piece.data.push_back('F');
                piece.data.push_back(static_cast<uint8_t>(
                    (at == 0 ? kFirst : 0) | (at + n == frame.data.size() ? kLast : 0) |
                    (frame.text ? kText : 0) | (index << 4)));
                piece.data.insert(piece.data.end(), frame.data.begin() + at,
                                  frame.data.begin() + at + n);
                m_queued[index] += 2;
                queue.push_back(std::move(piece));
            }
        } else {
            queue.push_back(std::move(frame));
        }
    }
    pump(kPumpBudget);
    return true;
}

bool Link::nextFrame(rtc::message_variant& out, size_t& size, size_t& budget) {
    for (size_t lane = 0; lane < kLanes; ++lane) {
        std::deque<Frame>& queue = m_lanes[lane];
        if (queue.empty())
            continue;
        const bool bulk = lane >= static_cast<size_t>(Lane::Range);
        if (bulk && (budget == 0 || m_channel->bufferedAmount() >= kWindow))
            return false;
        Frame frame = std::move(queue.front());
        queue.pop_front();
        size = frame.data.size();
        m_queued[lane] -= size;
        if (bulk)
            budget -= std::min(budget, size);
        out = wrap(std::move(frame));
        return true;
    }
    return false;
}

rtc::message_variant Link::wrap(Frame frame) {
    if (m_sealed)
        return m_secure->seal(frame.text ? 0 : 1, frame.data.data(), frame.data.size());
    if (frame.text)
        return std::string(frame.data.begin(), frame.data.end());
    const auto* bytes = reinterpret_cast<const std::byte*>(frame.data.data());
    return rtc::binary(bytes, bytes + frame.data.size());
}

void Link::pump(size_t budget) {
    if (!m_ready || m_closed)
        return;
    bool broken = false;
    {
        std::unique_lock lock(m_mutex);
        // One sender at a time keeps the order (and the encryption counter) right. The channel
        // may call back from inside send(), so the lock is not held across it.
        if (m_pumping) {
            m_pumpAgain = true;
            return;
        }
        m_pumping = true;
        rtc::message_variant message;
        size_t size = 0;
        do {
            m_pumpAgain = false;
            while (nextFrame(message, size, budget)) {
                lock.unlock();
                // Throws when the peer has just gone, whatever isOpen() said a moment ago.
                bool failed = false;
                try {
                    m_channel->send(std::move(message));
                } catch (const std::exception& e) {
                    LogWarn("link") << "Send failed: " << e.what() << std::endl;
                    failed = true;
                }
                lock.lock();
                // The other side counts sealed frames: after a lost one it understands nothing.
                broken = broken || (failed && m_sealed);
                if (broken || (failed && !m_channel->isOpen())) {
                    for (auto& queue : m_lanes)
                        queue.clear();
                    m_queued.fill(0);
                }
            }
        } while (m_pumpAgain);
        m_pumping = false;
    }
    if (broken)
        m_channel->close(); // the guest comes back by itself
}

void Link::rawText(const std::string& text) {
    try {
        m_channel->send(text);
    } catch (const std::exception& e) {
        LogWarn("link") << "Send failed: " << e.what() << std::endl;
    }
}

size_t Link::queuedBytes(Lane lane) const {
    std::lock_guard lock(m_mutex);
    return m_queued[static_cast<size_t>(lane)];
}

size_t Link::bufferedAmount() const {
    size_t total = m_channel->bufferedAmount();
    std::lock_guard lock(m_mutex);
    for (const size_t queued : m_queued)
        total += queued;
    return total;
}
