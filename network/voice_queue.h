#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

// Received voice waiting to be played. A network hiccup delivers a burst of late
// audio; if all of it were played, the call would stay that far behind for good.
// Past maxBytes the oldest audio is skipped down to targetBytes instead.
class VoiceQueue {
public:
    void setLimits(size_t targetBytes, size_t maxBytes) {
        m_target = targetBytes;
        m_max = maxBytes;
    }

    void push(const std::vector<uint8_t>& data) {
        // Whole 16-bit samples only; an odd byte would turn the rest into noise.
        const size_t whole = data.size() & ~size_t{1};
        const size_t size = std::min(whole, m_max);
        if (size == 0)
            return;
        const auto end = data.begin() + static_cast<std::ptrdiff_t>(whole);
        m_chunks.emplace_back(end - static_cast<std::ptrdiff_t>(size), end);
        m_bytes += size;
        if (m_bytes > m_max)
            skip(m_bytes - m_target);
    }

    // Copies up to `size` bytes into dst and returns how many.
    size_t pop(uint8_t* dst, size_t size) {
        size_t copied = 0;
        while (copied < size && !m_chunks.empty()) {
            const auto& front = m_chunks.front();
            const size_t n = std::min(size - copied, front.size() - m_offset);
            std::memcpy(dst + copied, front.data() + m_offset, n);
            copied += n;
            advance(n);
        }
        return copied;
    }

    size_t bytes() const { return m_bytes; }

    void clear() {
        m_chunks.clear();
        m_offset = 0;
        m_bytes = 0;
    }

private:
    void advance(size_t n) {
        m_offset += n;
        m_bytes -= n;
        if (m_offset >= m_chunks.front().size()) {
            m_chunks.pop_front();
            m_offset = 0;
        }
    }

    void skip(size_t bytes) {
        bytes &= ~size_t{1};
        while (bytes > 0 && !m_chunks.empty()) {
            const size_t n = std::min(bytes, m_chunks.front().size() - m_offset);
            advance(n);
            bytes -= n;
        }
    }

    std::deque<std::vector<uint8_t>> m_chunks;
    size_t m_offset = 0;
    size_t m_bytes = 0;
    size_t m_target = 0;
    size_t m_max = 0;
};
