#pragma once

#include <array>
#include <complex>
#include <cstdint>
#include <vector>

#include "sample_ring.h"

// Lines up "what the speaker plays" with "what the microphone hears", so the echo
// canceller only has to learn the room and not the sound cards.
//
// Two things move the two apart: the way through both sound cards (10 ms for a laptop, 300 ms for
// Bluetooth), found here by correlating the two signals; and two clocks that never run at quite the
// same speed, measured over the last minute and evened out by resampling.
class EchoReference {
public:
    static constexpr int kFrame = 960;
    EchoReference();

    void reset();
    // What came in since the last call. `ref` is the count and time of the newest sample.
    void push(const int16_t* samples, size_t n);
    // The reference for one microphone frame. micStamp: the time and count at which the
    // frame's last sample was recorded; refStamp: the newest reference sample.
    // Returns false while there is nothing to go by (out is silence).
    bool pull(const int16_t* mic, SampleRing::Stamp micStamp, SampleRing::Stamp refStamp, int16_t* out);

    // The delay just moved; what the canceller learned is worthless now.
    bool takeJump() { const bool j = m_jumped; m_jumped = false; return j; }
    // The speaker can be heard in the microphone (false with headphones).
    bool echoHeard() const { return m_heard > 0; }
    double delayMs() const { return m_setpoint / 48.0; }
    double driftPpm() const { return m_slope / 48000.0 * 1e6; }

private:
    void trackClock(SampleRing::Stamp mic, SampleRing::Stamp ref, double seconds);
    void findDelay(const int16_t* mic, const int16_t* ref);

    // Reference samples, by absolute index.
    std::vector<int16_t> m_history;
    int64_t m_written = 0;
    double m_read = -1.0;
    double m_setpoint = 0.0;   // samples between the newest reference and the one we use
    bool m_jumped = false;

    // refIndex - micIndex at the same moment: one value per second, and the line through them.
    double m_micEarly = 0.0, m_refEarly = 0.0, m_secondStart = 0.0;
    bool m_secondEmpty = true;
    std::vector<std::array<double, 2>> m_seconds;
    double m_slope = 0.0, m_level = 0.0, m_levelTime = 0.0;
    bool m_levelKnown = false;
    int64_t m_origin = -1;

    // Correlation at 8 kHz.
    static constexpr int kFft = 8192;
    std::vector<float> m_micLow, m_refLow;
    std::array<float, 4> m_micFilter{}, m_refFilter{};
    std::vector<std::complex<float>> m_cross;
    std::vector<float> m_crossSize;
    int m_sinceFind = 0, m_agree = 0, m_heard = 0;
    double m_lastLag = 0.0;
};
