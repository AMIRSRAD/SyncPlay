#pragma once

#include <algorithm>
#include <cmath>

// Adds voices up. When several people talk at once the sum is turned down smoothly instead of
// being cut off, which would crackle.
class VoiceMixer {
public:
    static constexpr int kFrame = 960;

    void begin() { std::fill(m_sum, m_sum + kFrame, 0.0f); }
    void add(const float* voice) {
        for (int i = 0; i < kFrame; ++i)
            m_sum[i] += voice[i];
    }
    // The finished frame, never outside -1..1.
    void finish(float volume, int16_t* out) {
        float peak = 0.0f;
        for (int i = 0; i < kFrame; ++i) {
            // Volume changes glide over one frame, so the slider does not click.
            m_sum[i] *= m_volume + (volume - m_volume) * static_cast<float>(i) / kFrame;
            peak = std::max(peak, std::abs(m_sum[i]));
        }
        m_volume = volume;
        const float wanted = peak > kCeiling ? kCeiling / peak : 1.0f;
        // Down within 2.5 ms, up again over a third of a second.
        const float to = wanted < m_gain ? wanted : std::min(wanted, m_gain + 0.06f * (1.0f - m_gain) + 0.002f);
        const int ramp = to < m_gain ? 120 : kFrame;
        for (int i = 0; i < kFrame; ++i) {
            const float g = i < ramp ? m_gain + (to - m_gain) * static_cast<float>(i) / static_cast<float>(ramp) : to;
            float x = m_sum[i] * g;
            if (const float a = std::abs(x); a > kCeiling) // only during those 2.5 ms
                x = std::copysign(kCeiling + (1.0f - kCeiling) * std::tanh((a - kCeiling) / (1.0f - kCeiling)), x);
            out[i] = static_cast<int16_t>(x * 32767.0f);
        }
        m_gain = to;
    }

private:
    static constexpr float kCeiling = 0.85f;
    float m_sum[kFrame] = {};
    float m_gain = 1.0f, m_volume = 0.0f;
};
