#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Samples from one thread to another without locks: a sound card callback on one side,
// the voice worker on the other. Also remembers when the last block was written, so the
// speeds of two sound cards can be compared (see EchoReference).
class SampleRing {
public:
    explicit SampleRing(size_t capacityPow2 = 1u << 15) : m_data(capacityPow2), m_mask(capacityPow2 - 1) {}

    // Writer thread. What does not fit is dropped.
    void write(const int16_t* in, size_t n, int64_t nowNs) {
        const uint64_t w = m_write.load(std::memory_order_relaxed);
        const size_t space = m_data.size() - static_cast<size_t>(w - m_read.load(std::memory_order_acquire));
        n = std::min(n, space);
        const size_t at = static_cast<size_t>(w) & m_mask, first = std::min(n, m_data.size() - at);
        std::memcpy(m_data.data() + at, in, first * sizeof(int16_t));
        std::memcpy(m_data.data(), in + first, (n - first) * sizeof(int16_t));
        // Odd while the pair below changes; the reader tries again.
        m_version.fetch_add(1, std::memory_order_acq_rel);
        m_stampCount.store(w + n, std::memory_order_relaxed);
        m_stampNs.store(nowNs, std::memory_order_relaxed);
        m_version.fetch_add(1, std::memory_order_release);
        m_write.store(w + n, std::memory_order_release);
    }

    // Reader thread.
    size_t read(int16_t* out, size_t n) {
        const uint64_t r = m_read.load(std::memory_order_relaxed);
        n = std::min(n, static_cast<size_t>(m_write.load(std::memory_order_acquire) - r));
        const size_t at = static_cast<size_t>(r) & m_mask, first = std::min(n, m_data.size() - at);
        std::memcpy(out, m_data.data() + at, first * sizeof(int16_t));
        std::memcpy(out + first, m_data.data(), (n - first) * sizeof(int16_t));
        m_read.store(r + n, std::memory_order_release);
        return n;
    }

    size_t size() const {
        return static_cast<size_t>(m_write.load(std::memory_order_acquire) - m_read.load(std::memory_order_acquire));
    }

    // Reader thread. How many samples were ever written, and when the last one arrived.
    struct Stamp { uint64_t count = 0; int64_t ns = 0; };
    Stamp stamp() const {
        Stamp s;
        for (int tries = 0; tries < 8; ++tries) {
            const uint32_t before = m_version.load(std::memory_order_acquire);
            s.count = m_stampCount.load(std::memory_order_relaxed);
            s.ns = m_stampNs.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (!(before & 1) && before == m_version.load(std::memory_order_relaxed))
                break;
        }
        return s;
    }

    // Only while neither side is running.
    void clear() {
        m_write = 0; m_read = 0; m_stampCount = 0; m_stampNs = 0;
    }

private:
    std::vector<int16_t> m_data;
    size_t m_mask;
    std::atomic<uint64_t> m_write{0}, m_read{0};
    std::atomic<uint64_t> m_stampCount{0};
    std::atomic<int64_t> m_stampNs{0};
    std::atomic<uint32_t> m_version{0};
};
