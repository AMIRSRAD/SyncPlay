#include "range_server.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>

#include "../core/logging.h"
#include "../core/utf.h"

namespace {
constexpr size_t kPieceSize = 48 * 1024;       // fits a data channel message with room to spare
constexpr size_t kQueueAhead = 192 * 1024;     // per guest, waiting in its Range lane
constexpr size_t kMaxRequests = 64;            // waiting per guest
constexpr size_t kIdSize = 16;
constexpr size_t kHeader = 1 + 4 + 1 + 8;

uint64_t readNumber(const uint8_t* from, int bytes) {
    uint64_t value = 0;
    for (int i = 0; i < bytes; ++i)
        value = (value << 8) | from[i];
    return value;
}

void writeNumber(uint8_t* to, uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; --i, value >>= 8)
        to[i] = static_cast<uint8_t>(value);
}
} // namespace

struct RangeServer::Impl {
    struct Request {
        uint32_t number = 0;
        uint64_t offset = 0;
        uint32_t left = 0;
        std::string id;
    };
    struct Guest {
        Link* key = nullptr; // only compared
        std::weak_ptr<Link> link;
        std::deque<Request> requests;
    };

    std::mutex mutex;
    std::condition_variable wake;
    std::vector<std::shared_ptr<Guest>> guests; // in turn
    size_t turn = 0;
    std::string id, path;
    int64_t size = 0;
    uint64_t fileVersion = 0;
    uint64_t events = 0; // counts up with every wake, so none is missed
    bool stop = false;
    bool running = false;

    // The next guest with something to do and room for it. `held` keeps the links alive until
    // the mutex is free again: the last owner of a link waits for its callbacks, and those may
    // be waiting for this mutex.
    std::shared_ptr<Guest> next(bool& waiting, std::vector<std::shared_ptr<Link>>& held) {
        waiting = false;
        std::erase_if(guests, [&](const auto& guest) {
            held.push_back(guest->link.lock());
            return !held.back() || !held.back()->isOpen();
        });
        for (size_t i = 0; i < guests.size(); ++i) {
            const auto guest = guests[(turn + i) % guests.size()];
            if (guest->requests.empty())
                continue;
            held.push_back(guest->link.lock());
            if (held.back() && held.back()->queuedBytes(Link::Lane::Range) < kQueueAhead) {
                turn = (turn + i + 1) % guests.size();
                return guest;
            }
            waiting = true;
        }
        return nullptr;
    }

    static void run(std::shared_ptr<Impl> self) {
        std::ifstream file;
        uint64_t openVersion = ~0ull;
        std::vector<std::shared_ptr<Link>> held;
        std::unique_lock lock(self->mutex);
        while (!self->stop) {
            const uint64_t seen = self->events;
            bool waiting = false;
            const auto guest = self->next(waiting, held);
            if (!guest) {
                lock.unlock();
                held.clear();
                lock.lock();
                const bool woken = self->wake.wait_for(
                    lock, waiting ? std::chrono::milliseconds(10) : std::chrono::milliseconds(20000),
                    [&] { return self->stop || self->events != seen; });
                if (!woken && !waiting && self->guests.empty())
                    break; // nobody streams: no thread either
                continue;
            }
            Request& request = guest->requests.front();
            const uint32_t number = request.number;
            const uint64_t offset = request.offset;
            const bool known = !self->id.empty() && request.id == self->id &&
                               offset < static_cast<uint64_t>(self->size);
            size_t want = 0;
            if (known) {
                want = static_cast<size_t>(std::min<uint64_t>(
                    {kPieceSize, request.left, static_cast<uint64_t>(self->size) - offset}));
                request.offset += want;
                request.left -= static_cast<uint32_t>(want);
                if (offset + want >= static_cast<uint64_t>(self->size))
                    request.left = 0;
            }
            const bool last = !known || request.left == 0;
            if (last)
                guest->requests.pop_front();
            const std::string path = self->path;
            const uint64_t version = self->fileVersion;
            const auto link = guest->link.lock();
            lock.unlock();
            held.clear();

            std::vector<uint8_t> frame(kHeader + want);
            size_t got = 0;
            if (known) {
                if (version != openVersion) {
                    file = std::ifstream(PathFromUtf8(path), std::ios::binary);
                    openVersion = version;
                }
                file.clear();
                file.seekg(static_cast<std::streamoff>(offset));
                file.read(reinterpret_cast<char*>(frame.data() + kHeader),
                          static_cast<std::streamsize>(want));
                got = static_cast<size_t>(std::max<std::streamsize>(file.gcount(), 0));
                if (got < want)
                    LogWarn("ranges") << "Could not read the film at " << offset << std::endl;
            }
            const bool failed = !known || got < want;
            frame.resize(failed ? kHeader : kHeader + got);
            frame[0] = 'D';
            writeNumber(&frame[1], number, 4);
            frame[5] = static_cast<uint8_t>((last || failed ? 1 : 0) | (failed ? 2 : 0));
            writeNumber(&frame[6], offset, 8);
            if (link)
                link->sendBinary(Link::Lane::Range, std::move(frame));
            lock.lock();
            if (failed && !last)
                std::erase_if(guest->requests, [&](const Request& r) { return r.number == number; });
        }
        self->running = false;
    }
};

RangeServer::RangeServer() : m(std::make_shared<Impl>()) {}

RangeServer::~RangeServer() {
    std::lock_guard lock(m->mutex);
    m->stop = true;
    ++m->events;
    m->wake.notify_all();
}

void RangeServer::setFile(const std::string& id, const std::string& utf8Path, int64_t size) {
    std::lock_guard lock(m->mutex);
    if (m->id == id && m->path == utf8Path && m->size == size)
        return;
    m->id = id.size() == kIdSize && size > 0 ? id : std::string();
    m->path = utf8Path;
    m->size = size;
    ++m->fileVersion;
    ++m->events;
    m->wake.notify_all();
}

void RangeServer::onRequest(const std::shared_ptr<Link>& link, const std::vector<uint8_t>& frame) {
    if (!link || frame.size() != 1 + 4 + 8 + 4 + kIdSize || frame[0] != 'R')
        return;
    Impl::Request request;
    request.number = static_cast<uint32_t>(readNumber(&frame[1], 4));
    request.offset = readNumber(&frame[5], 8);
    request.left = static_cast<uint32_t>(readNumber(&frame[13], 4));
    request.id.assign(frame.begin() + 17, frame.end());

    std::lock_guard lock(m->mutex);
    auto it = std::find_if(m->guests.begin(), m->guests.end(),
                           [&](const auto& guest) { return guest->key == link.get(); });
    if (it == m->guests.end()) {
        m->guests.push_back(std::make_shared<Impl::Guest>(Impl::Guest{link.get(), link, {}}));
        it = m->guests.end() - 1;
    }
    std::deque<Impl::Request>& waiting = (*it)->requests;
    if (request.left == 0) {
        waiting.clear();
        return;
    }
    if (request.left > kMaxLength || waiting.size() >= kMaxRequests)
        return;
    waiting.push_back(std::move(request));
    if (!m->running) {
        m->running = true;
        std::thread(Impl::run, m).detach();
    }
    ++m->events;
    m->wake.notify_all();
}

void RangeServer::onDrained() {
    std::lock_guard lock(m->mutex);
    ++m->events;
    m->wake.notify_all();
}

void RangeServer::forget(const std::shared_ptr<Link>& link) {
    std::lock_guard lock(m->mutex);
    std::erase_if(m->guests, [&](const auto& guest) { return guest->key == link.get(); });
}
