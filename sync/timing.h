#pragma once

#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <optional>

// How far the host's clock is ahead of ours. The answer to a ping that came back fastest spent
// the least time in queues, so it says most about the clocks; the best one of the last minute
// counts. Any thread.
class ClockSync {
public:
    void reset() {
        std::lock_guard lock(m_mutex);
        m_samples.clear();
        m_rttMs = 0.0;
    }

    // All in milliseconds: our clock when the ping left and when the answer came, theirs in between.
    void add(double sentMs, double receivedMs, double theirsMs) {
        const double rtt = receivedMs - sentMs;
        if (!addRtt(rtt) || !std::isfinite(theirsMs))
            return;
        std::lock_guard lock(m_mutex);
        m_samples.push_back({receivedMs, rtt, theirsMs - (sentMs + receivedMs) / 2.0});
        while (m_samples.size() > 64 || receivedMs - m_samples.front().at > 60000.0)
            m_samples.pop_front();
    }

    // 1.x hosts only echo; that still tells how long the way is.
    bool addRtt(double rttMs) {
        if (!(rttMs >= 0.0) || rttMs > 5000.0)
            return false;
        std::lock_guard lock(m_mutex);
        // Smooth, so one congested probe doesn't swing the compensation.
        m_rttMs = m_rttMs <= 0.0 ? rttMs : m_rttMs * 0.8 + rttMs * 0.2;
        return true;
    }

    // Host's clock now, once known.
    std::optional<double> theirs(double nowMs) const {
        std::lock_guard lock(m_mutex);
        if (m_samples.empty())
            return std::nullopt;
        const auto best = std::min_element(
            m_samples.begin(), m_samples.end(),
            [](const Sample& a, const Sample& b) { return a.rtt < b.rtt; });
        return nowMs + best->offset;
    }

    double rttMs() const {
        std::lock_guard lock(m_mutex);
        return m_rttMs;
    }

private:
    struct Sample { double at, rtt, offset; };
    mutable std::mutex m_mutex;
    std::deque<Sample> m_samples;
    double m_rttMs = 0.0;
};

// A position that moves on by itself. Players report theirs in steps of a video frame (42 ms at
// 24 fps) and measurements arrive late or early; this averages that out, so two computers can be
// compared to a few milliseconds. A real jump is taken over at once.
class Playhead {
public:
    explicit Playhead(double smoothingSeconds, double jump)
            : m_smoothing(smoothingSeconds), m_jump(jump) {}

    void reset() { m_valid = false; }
    bool valid() const { return m_valid; }

    // Returns true when this was a jump (or the first sample).
    bool sample(double position, double nowMs, double speed) {
        if (m_valid) {
            const double expected = at(nowMs); // at the speed it had until now
            const double error = position - expected;
            if (std::abs(error) < m_jump) {
                const double dt = std::max(0.0, nowMs - m_at) / 1000.0;
                m_position = expected + error * (1.0 - std::exp(-dt / m_smoothing));
                m_at = nowMs;
                m_speed = speed;
                return false;
            }
        }
        m_position = position;
        m_at = nowMs;
        m_speed = speed;
        m_valid = true;
        return true;
    }

    double at(double nowMs) const {
        return m_position + (nowMs - m_at) / 1000.0 * m_speed;
    }
    double speed() const { return m_speed; }

private:
    double m_smoothing, m_jump;
    bool m_valid = false;
    double m_position = 0.0, m_at = 0.0, m_speed = 1.0;
};
