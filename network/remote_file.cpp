#include "remote_source.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>

#include "../core/logging.h"

namespace {
using Clock = std::chrono::steady_clock;

constexpr int64_t kPiece = 256 * 1024;
constexpr int64_t kCacheLimit = 64 * 1024 * 1024;
constexpr int64_t kMaxAhead = 32 * 1024 * 1024;
constexpr int kMinInFlight = 2;
constexpr int kMaxInFlight = 8;
constexpr double kInFlightSeconds = 0.5; // ask for this much of the measured speed at a time
constexpr auto kStalled = std::chrono::seconds(10);
constexpr auto kNoStreamPatience = std::chrono::seconds(30);
constexpr size_t kAnswerHeader = 1 + 4 + 1 + 8;

void append(std::vector<uint8_t>& out, uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; --i)
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

uint64_t readNumber(const uint8_t* from, int bytes) {
    uint64_t value = 0;
    for (int i = 0; i < bytes; ++i)
        value = (value << 8) | from[i];
    return value;
}

std::mutex g_mutex;
std::vector<std::weak_ptr<RemoteSource>> g_sources;
} // namespace

struct RemoteSource::Shared {
    // Bytes [lo, hi) of the piece are here. A piece may start in the middle, so that a jump
    // into it does not first fetch what comes before.
    struct Piece {
        std::vector<uint8_t> data;
        int64_t lo = 0, hi = 0;
        uint32_t request = 0; // 0 = not asked for
        Clock::time_point lastData{};
        uint64_t used = 0;
    };
    struct Reader {
        int64_t position = 0;
        int64_t ahead = 0;
        bool cancelled = false;
    };
    using Frames = std::vector<std::vector<uint8_t>>;

    std::mutex mutex;
    std::condition_variable wake;
    std::string id;
    int64_t size = 0;
    bool closed = false;
    std::function<bool(std::vector<uint8_t>)> send;
    std::map<int64_t, Piece> pieces;
    std::vector<Reader*> readers;
    int64_t cached = 0;
    int inFlight = 0;
    uint32_t lastRequest = 0;
    uint32_t firstValid = 1; // answers to older requests belong to another file
    uint64_t useCounter = 0;
    Clock::time_point missingSince{};
    Clock::time_point retryAt{};

    double speed = 0.0; // bytes per second
    int64_t measured = 0;
    Clock::time_point measureStart{};

    int64_t lengthOf(int64_t index) const { return std::min(kPiece, size - index * kPiece); }

    void withdraw(Piece& piece) {
        if (!piece.request)
            return;
        piece.request = 0;
        --inFlight;
    }

    void dropAll() {
        pieces.clear();
        cached = 0;
        inFlight = 0;
        firstValid = lastRequest + 1;
        measured = 0;
    }

    int allowedInFlight() const {
        const int wanted = 1 + static_cast<int>(speed * kInFlightSeconds / kPiece);
        return std::clamp(wanted, kMinInFlight, kMaxInFlight);
    }

    // Asks for the piece holding `offset`, from there on. False when nothing had to be done.
    bool ask(int64_t offset, Frames& frames) {
        const int64_t index = offset / kPiece;
        const int64_t inside = offset - index * kPiece;
        Piece& piece = pieces[index];
        if (inside < piece.lo) { // came back to a part that was skipped
            withdraw(piece);
            cached -= static_cast<int64_t>(piece.data.size());
            piece = {};
        }
        piece.used = ++useCounter;
        if (piece.request || piece.hi >= lengthOf(index))
            return false;
        if (piece.data.empty()) {
            piece.data.resize(static_cast<size_t>(lengthOf(index)));
            cached += lengthOf(index);
            piece.lo = piece.hi = inside & ~int64_t{4095};
        }
        piece.request = ++lastRequest;
        if (piece.request == 0)
            piece.request = ++lastRequest;
        piece.lastData = Clock::now();
        if (++inFlight == 1) {
            measureStart = piece.lastData;
            measured = 0;
        }
        std::vector<uint8_t> frame{'R'};
        append(frame, piece.request, 4);
        append(frame, static_cast<uint64_t>(index * kPiece + piece.hi), 8);
        append(frame, static_cast<uint64_t>(lengthOf(index) - piece.hi), 4);
        frame.insert(frame.end(), id.begin(), id.end());
        frames.push_back(std::move(frame));
        return true;
    }

    void withdrawAll(Frames& frames) {
        for (auto& entry : pieces)
            withdraw(entry.second);
        std::vector<uint8_t> frame{'R'};
        append(frame, 0, 4);
        append(frame, 0, 8);
        append(frame, 0, 4);
        frame.insert(frame.end(), id.begin(), id.end());
        frames.push_back(std::move(frame));
    }

    bool wanted(int64_t index) const {
        return std::any_of(readers.begin(), readers.end(), [&](const Reader* reader) {
            const int64_t start = index * kPiece;
            return !reader->cancelled && start + kPiece > reader->position &&
                   start <= reader->position + reader->ahead;
        });
    }

    bool have(int64_t offset) const {
        const auto it = pieces.find(offset / kPiece);
        const int64_t inside = offset % kPiece;
        return it != pieces.end() && inside >= it->second.lo && inside < it->second.hi;
    }

    // Fills the free request slots: first what a reader waits for, then reading ahead.
    void schedule(Frames& frames) {
        if (!send || closed || id.empty() || Clock::now() < retryAt)
            return;
        const auto now = Clock::now();
        for (auto& [index, piece] : pieces) {
            if (piece.request && now - piece.lastData > kStalled)
                withdraw(piece);
        }
        // A jump: what is on its way belongs to the old place. Withdraw it, or the reader
        // waits behind it on a slow connection.
        for (const Reader* reader : readers) {
            if (reader->cancelled || reader->position >= size || have(reader->position))
                continue;
            const auto it = pieces.find(reader->position / kPiece);
            const bool coming = it != pieces.end() && it->second.request &&
                                reader->position % kPiece >= it->second.lo;
            const bool useless = std::any_of(pieces.begin(), pieces.end(), [&](const auto& entry) {
                return entry.second.request && !wanted(entry.first);
            });
            if (!coming && useless) {
                withdrawAll(frames);
                break;
            }
        }
        for (const Reader* reader : readers) {
            if (!reader->cancelled && reader->position < size && !have(reader->position))
                ask(reader->position, frames); // never held up by reading ahead
        }
        for (int64_t step = 0; step <= kMaxAhead / kPiece && inFlight < allowedInFlight(); ++step) {
            for (const Reader* reader : readers) {
                const int64_t index = reader->position / kPiece + step;
                if (reader->cancelled || index * kPiece >= size || step * kPiece > reader->ahead ||
                    inFlight >= allowedInFlight())
                    continue;
                ask(step == 0 ? reader->position : index * kPiece, frames);
            }
        }
        // Forget what was used longest ago, never what is wanted or on its way.
        while (cached > kCacheLimit) {
            auto oldest = pieces.end();
            for (auto it = pieces.begin(); it != pieces.end(); ++it) {
                if (!it->second.request && !wanted(it->first) &&
                    (oldest == pieces.end() || it->second.used < oldest->second.used))
                    oldest = it;
            }
            if (oldest == pieces.end())
                break;
            cached -= static_cast<int64_t>(oldest->second.data.size());
            pieces.erase(oldest);
        }
    }

    // Sends with the lock released: sending may run other callbacks on this thread.
    void sendAll(std::unique_lock<std::mutex>& lock, Frames& frames) {
        if (frames.empty())
            return;
        const auto sender = send;
        lock.unlock();
        bool sent = sender != nullptr;
        for (auto& frame : frames)
            sent = sent && sender(std::move(frame));
        frames.clear();
        lock.lock();
        if (!sent) { // went down just now; setSender() starts again
            for (auto& entry : pieces)
                withdraw(entry.second);
        }
    }

    int64_t copy(int64_t offset, char* buffer, int64_t bytes) {
        int64_t done = 0;
        while (done < bytes) {
            const auto it = pieces.find((offset + done) / kPiece);
            if (it == pieces.end())
                break;
            Piece& piece = it->second;
            const int64_t inside = (offset + done) % kPiece;
            if (inside < piece.lo || inside >= piece.hi)
                break;
            const int64_t n = std::min(bytes - done, piece.hi - inside);
            std::memcpy(buffer + done, piece.data.data() + inside, static_cast<size_t>(n));
            piece.used = ++useCounter;
            done += n;
        }
        return done;
    }
};

class RemoteSource::File : public RemoteFile {
public:
    File(std::shared_ptr<Shared> shared, std::string id)
            : m(std::move(shared)), m_id(std::move(id)), m_size(m->size) {
        m->readers.push_back(&m_reader); // the caller holds the lock
    }
    ~File() override {
        std::lock_guard lock(m->mutex);
        std::erase(m->readers, &m_reader);
    }

    int64_t size() const override { return m_size; }

    int64_t read(int64_t offset, char* buffer, uint64_t bytes) override {
        if (offset < 0 || !buffer)
            return -1;
        if (offset >= m_size || bytes == 0)
            return 0;
        const int64_t wanted = static_cast<int64_t>(
            std::min<uint64_t>(bytes, static_cast<uint64_t>(m_size - offset)));
        std::unique_lock lock(m->mutex);
        // Reading on: look further ahead each time. Anywhere else: only what is needed now.
        const bool onward = offset >= m_reader.position && offset <= m_reader.position + 2 * kPiece;
        m_reader.ahead = onward ? std::min(std::max(m_reader.ahead * 2, kPiece), kMaxAhead)
                                : kPiece;
        m_reader.position = offset;
        Shared::Frames frames;
        for (;;) {
            if (m_reader.cancelled || m->closed || m->id != m_id)
                return -1;
            const int64_t got = m->copy(offset, buffer, wanted);
            if (got > 0)
                m_reader.position = offset + got;
            m->schedule(frames);
            m->sendAll(lock, frames);
            if (got > 0)
                return got;
            if (m_reader.cancelled || m->closed || m->id != m_id || m->have(offset))
                continue;
            m->wake.wait_for(lock, std::chrono::milliseconds(500));
        }
    }

    void cancel() override {
        std::lock_guard lock(m->mutex);
        m_reader.cancelled = true;
        m->wake.notify_all();
    }

private:
    std::shared_ptr<Shared> m;
    const std::string m_id;
    const int64_t m_size;
    Shared::Reader m_reader;
};

RemoteSource::RemoteSource() : m(std::make_shared<Shared>()) {}

std::shared_ptr<RemoteSource> RemoteSource::create() {
    const std::shared_ptr<RemoteSource> source(new RemoteSource);
    std::lock_guard lock(g_mutex);
    std::erase_if(g_sources, [](const auto& known) { return known.expired(); });
    g_sources.push_back(source);
    return source;
}

RemoteSource::~RemoteSource() { close(); }

void RemoteSource::setOffer(const std::string& id, int64_t size) {
    std::lock_guard lock(m->mutex);
    const bool usable = id.size() == 16 && size > 0;
    const std::string next = usable ? id : std::string();
    if (next == m->id && (next.empty() || size == m->size))
        return;
    m->id = next;
    m->size = usable ? size : 0;
    m->missingSince = {};
    m->dropAll();
    m->wake.notify_all();
}

void RemoteSource::setSender(std::function<bool(std::vector<uint8_t>)> send) {
    Shared::Frames frames;
    std::unique_lock lock(m->mutex);
    m->send = std::move(send);
    // Whatever was asked on the old connection will not come.
    for (auto& entry : m->pieces)
        m->withdraw(entry.second);
    m->firstValid = m->lastRequest + 1;
    m->schedule(frames);
    m->sendAll(lock, frames);
    m->wake.notify_all();
}

void RemoteSource::onData(const std::vector<uint8_t>& frame) {
    if (frame.size() < kAnswerHeader || frame[0] != 'D')
        return;
    const uint32_t request = static_cast<uint32_t>(readNumber(&frame[1], 4));
    const uint8_t flags = frame[5];
    const uint64_t offset = readNumber(&frame[6], 8);
    const int64_t bytes = static_cast<int64_t>(frame.size() - kAnswerHeader);

    Shared::Frames frames;
    std::unique_lock lock(m->mutex);
    if (m->closed || request < m->firstValid || offset >= static_cast<uint64_t>(m->size))
        return;
    const int64_t at = static_cast<int64_t>(offset);
    const auto it = m->pieces.find(at / kPiece);
    if (it == m->pieces.end())
        return;
    Shared::Piece& piece = it->second;
    const auto now = Clock::now();
    if (flags & 2) {
        if (piece.request != request)
            return;
        // The host has no such stream right now: perhaps it is just starting again.
        m->withdraw(piece);
        if (m->missingSince == Clock::time_point{})
            m->missingSince = now;
        m->retryAt = now + std::chrono::seconds(1);
        if (now - m->missingSince > kNoStreamPatience)
            m->id.clear();
        m->wake.notify_all();
        return;
    }
    m->missingSince = {};
    // Also welcome from a withdrawn request, as long as it continues what is here.
    if (at % kPiece != piece.hi || piece.hi + bytes > static_cast<int64_t>(piece.data.size()))
        return;
    std::memcpy(piece.data.data() + piece.hi, frame.data() + kAnswerHeader,
                static_cast<size_t>(bytes));
    piece.hi += bytes;
    piece.lastData = now;

    m->measured += bytes;
    const double seconds = std::chrono::duration<double>(now - m->measureStart).count();
    if (seconds >= 0.25) {
        const double speed = static_cast<double>(m->measured) / seconds;
        m->speed = m->speed <= 0.0 ? speed : m->speed * 0.6 + speed * 0.4;
        m->measured = 0;
        m->measureStart = now;
    }
    if (piece.request && piece.hi >= static_cast<int64_t>(piece.data.size())) {
        m->withdraw(piece);
        m->schedule(frames);
        m->sendAll(lock, frames);
    }
    m->wake.notify_all();
}

void RemoteSource::close() {
    std::lock_guard lock(m->mutex);
    m->closed = true;
    m->send = nullptr;
    m->pieces.clear();
    m->wake.notify_all();
}

std::shared_ptr<RemoteFile> RemoteSource::open(const std::string& id) {
    std::lock_guard lock(m->mutex);
    if (m->closed || m->id.empty() || m->id != id)
        return nullptr;
    return std::make_shared<File>(m, id);
}

RemoteSource::Stats RemoteSource::stats() const {
    std::lock_guard lock(m->mutex);
    return {m->speed, m->cached, m->inFlight};
}

std::shared_ptr<RemoteFile> openRemoteFile(const std::string& id) {
    if (id.empty())
        return nullptr;
    std::lock_guard lock(g_mutex);
    for (const auto& known : g_sources) {
        if (const auto source = known.lock()) {
            if (auto file = source->open(id))
                return file;
        }
    }
    return nullptr;
}
