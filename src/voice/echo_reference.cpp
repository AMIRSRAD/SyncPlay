#include "echo_reference.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr int64_t kHistory = 1 << 17;       // 2.7 s
constexpr double kStart = 960.0;            // 20 ms: the reference always leads by at least this
constexpr double kLead = 240.0;             // keep the echo this far inside the canceller's window
constexpr int kBelieved = 20;                // half seconds
constexpr int kDecimate = 6;                // 48 -> 8 kHz

// Reading between two samples: a windowed sinc. Anything simpler dulls the high tones by an
// amount that changes with the position, and the canceller cannot follow that.
constexpr int kTaps = 16, kPhases = 128;
const std::array<std::array<float, kTaps>, kPhases + 1>& kernel() {
    static const auto table = [] {
        std::array<std::array<float, kTaps>, kPhases + 1> t{};
        for (int p = 0; p <= kPhases; ++p)
            for (int k = 0; k < kTaps; ++k) {
                const double x = k - kTaps / 2 + 1 - static_cast<double>(p) / kPhases;
                const double sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
                const double window = std::abs(x) < kTaps / 2 ? 0.5 + 0.5 * std::cos(std::numbers::pi * x / (kTaps / 2)) : 0.0;
                t[static_cast<size_t>(p)][static_cast<size_t>(k)] = static_cast<float>(sinc * window);
            }
        return t;
    }();
    return table;
}

void fft(std::vector<std::complex<float>>& a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double angle = 2.0 * std::numbers::pi / static_cast<double>(len) * (inverse ? 1.0 : -1.0);
        std::vector<std::complex<float>> w(len / 2);
        for (size_t k = 0; k < len / 2; ++k)
            w[k] = {static_cast<float>(std::cos(angle * static_cast<double>(k))),
                    static_cast<float>(std::sin(angle * static_cast<double>(k)))};
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w[k];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
    }
}

// Two one-pole low passes are enough before keeping every sixth sample: only the
// alignment depends on it, not the sound.
void lowRate(const int16_t* in, int n, std::array<float, 4>& z, std::vector<float>& out) {
    for (int i = 0; i < n; ++i) {
        float x = in[i];
        for (auto& s : z)
            x = s += 0.42f * (x - s);
        if (i % kDecimate == kDecimate - 1)
            out.push_back(x);
    }
}
}

EchoReference::EchoReference() : m_history(static_cast<size_t>(kHistory), 0) {
    reset();
}

void EchoReference::reset() {
    std::fill(m_history.begin(), m_history.end(), int16_t{0});
    m_written = 0;
    m_read = -1.0;
    m_setpoint = kStart;
    m_jumped = false;
    m_secondEmpty = true;
    m_seconds.clear();
    m_slope = 0.0;
    m_levelKnown = false;
    m_origin = -1;
    m_micLow.clear();
    m_refLow.clear();
    m_micFilter = {};
    m_refFilter = {};
    m_cross.assign(kFft / 2 + 1, {});
    m_crossSize.assign(kFft / 2 + 1, 0.0f);
    m_sinceFind = m_agree = 0;
    m_heard = kBelieved; // until ten seconds of sound prove otherwise
}

void EchoReference::push(const int16_t* samples, size_t n) {
    for (size_t i = 0; i < n; ++i)
        m_history[static_cast<size_t>((m_written + static_cast<int64_t>(i)) & (kHistory - 1))] = samples[i];
    m_written += static_cast<int64_t>(n);
}

// Callbacks come late by a millisecond or three, never early. So the earliest one of each second
// tells a sound card's clock far better than their average.
void EchoReference::trackClock(SampleRing::Stamp mic, SampleRing::Stamp ref, double seconds) {
    const auto early = [&](SampleRing::Stamp s) {
        return static_cast<double>(s.ns - m_origin) * 48000.0 / 1e9 - static_cast<double>(s.count);
    };
    const double micNow = early(mic), refNow = early(ref);
    if (!m_levelKnown || std::abs(micNow - refNow - (m_level + m_slope * (seconds - m_levelTime))) > 4800.0) {
        // The start, or a sound card dropped or repeated a stretch.
        m_levelKnown = true;
        m_seconds.clear();
        m_slope = 0.0;
        m_level = micNow - refNow;
        m_levelTime = m_secondStart = seconds;
        m_secondEmpty = true;
    }
    m_micEarly = m_secondEmpty ? micNow : std::min(m_micEarly, micNow);
    m_refEarly = m_secondEmpty ? refNow : std::min(m_refEarly, refNow);
    m_secondEmpty = false;
    if (seconds - m_secondStart < 1.0) {
        if (m_seconds.empty())
            m_level = m_micEarly - m_refEarly;
        return;
    }
    const double offset = m_micEarly - m_refEarly, at = (m_secondStart + seconds) / 2.0;
    m_secondStart = seconds;
    m_secondEmpty = true;
    // A step within one second is a glitch, not two clocks: those differ by 15 samples at most.
    if (!m_seconds.empty() && std::abs(offset - (m_level + m_slope * (at - m_levelTime))) > 240.0)
        m_seconds.clear();
    m_seconds.push_back({at, offset});
    if (m_seconds.size() > 60)
        m_seconds.erase(m_seconds.begin());

    const double n = static_cast<double>(m_seconds.size());
    double mt = 0.0, mo = 0.0, tt = 0.0, to = 0.0, rest = 0.0;
    for (const auto& s : m_seconds) { mt += s[0] / n; mo += s[1] / n; }
    for (const auto& s : m_seconds) { tt += (s[0] - mt) * (s[0] - mt); to += (s[0] - mt) * (s[1] - mo); }
    double slope = tt > 0.0 ? to / tt : 0.0;
    for (const auto& s : m_seconds) { const double e = s[1] - mo - slope * (s[0] - mt); rest += e * e; }
    // Only a slope that stands out from the noise: many sound cards share one clock, and there
    // a made-up drift would do harm.
    if (n < 4.0 || std::abs(slope) < 3.0 * std::sqrt(rest / std::max(1.0, n - 2.0) / std::max(tt, 1e-9)))
        slope = 0.0;
    m_slope = std::clamp(slope, -48.0, 48.0);
    m_level = mo;
    m_levelTime = mt;
}

bool EchoReference::pull(const int16_t* mic, SampleRing::Stamp micStamp, SampleRing::Stamp refStamp, int16_t* out) {
    std::fill(out, out + kFrame, int16_t{0});
    if (refStamp.count == 0 || m_written == 0)
        return false;
    if (m_origin < 0)
        m_origin = micStamp.ns;
    const double seconds = static_cast<double>(micStamp.ns - m_origin) / 1e9;
    trackClock(micStamp, refStamp, seconds);

    // Where the end of this frame lies in the reference.
    const double line = m_level + m_slope * (seconds - m_levelTime);
    const double target = static_cast<double>(micStamp.count) + line - m_setpoint - kFrame;
    double rate = 1.0 + m_slope / 48000.0;
    if (m_read < 0.0 || std::abs(target - m_read) > 720.0) {
        if (m_read >= 0.0)
            m_jumped = true;
        m_read = target;
    } else {
        rate += std::clamp((target - m_read) / (48000.0 * (m_seconds.size() < 10 ? 2.0 : 6.0)), -300e-6, 300e-6);
    }

    for (int i = 0; i < kFrame; ++i) {
        const double at = m_read + i * rate;
        const auto base = static_cast<int64_t>(std::floor(at));
        if (base < kTaps || base + kTaps >= m_written || m_written - base >= kHistory - kTaps)
            continue;
        const double phase = (at - static_cast<double>(base)) * kPhases;
        const auto p = static_cast<size_t>(phase);
        const float t = static_cast<float>(phase - static_cast<double>(p));
        const float *w0 = kernel()[p].data(), *w1 = kernel()[p + 1].data();
        float v = 0.0f;
        for (int k = 0; k < kTaps; ++k)
            v += m_history[static_cast<size_t>((base + k - kTaps / 2 + 1) & (kHistory - 1))] * (w0[k] + t * (w1[k] - w0[k]));
        out[i] = static_cast<int16_t>(std::clamp(std::round(v), -32768.0f, 32767.0f));
    }
    m_read += kFrame * rate;
    findDelay(mic, out);
    return true;
}

// Every half second: where in the microphone signal does the reference show up?
// The spectrum is averaged over time before it is normalised, so our own voice, which has
// nothing to do with the reference, cancels out.
void EchoReference::findDelay(const int16_t* mic, const int16_t* ref) {
    lowRate(mic, kFrame, m_micFilter, m_micLow);
    lowRate(ref, kFrame, m_refFilter, m_refLow);
    if (m_micLow.size() > kFft) {
        const auto extra = static_cast<std::ptrdiff_t>(m_micLow.size() - kFft);
        m_micLow.erase(m_micLow.begin(), m_micLow.begin() + extra);
        m_refLow.erase(m_refLow.begin(), m_refLow.begin() + extra);
    }
    if (++m_sinceFind < 25 || m_micLow.size() < kFft)
        return;
    m_sinceFind = 0;

    double energy = 0.0;
    for (const float x : m_refLow)
        energy += static_cast<double>(x) * x;
    if (energy / kFft < 100.0) // -70 dB: nothing is playing, nothing to learn
        return;

    // The newest half of the microphone against the whole reference: lags of 0-512 ms, and the
    // few negative ones that wrap around to the end.
    std::vector<std::complex<float>> x(kFft), y(kFft);
    const auto window = [](int i, int n) { return 0.5f - 0.5f * std::cos(2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(n)); };
    for (int i = 0; i < kFft / 2; ++i)
        x[static_cast<size_t>(i + kFft / 2 - 512)] = m_micLow[static_cast<size_t>(i + kFft / 2 - 512)] * window(i, kFft / 2);
    for (int i = 0; i < kFft; ++i)
        y[static_cast<size_t>(i)] = m_refLow[static_cast<size_t>(i)];
    fft(x, false);
    fft(y, false);
    std::vector<std::complex<float>> c(kFft);
    for (int k = 0; k <= kFft / 2; ++k) {
        const auto i = static_cast<size_t>(k);
        const auto p = x[i] * std::conj(y[i]);
        m_cross[i] = 0.75f * m_cross[i] + 0.25f * p;
        m_crossSize[i] = 0.75f * m_crossSize[i] + 0.25f * std::abs(p);
        const float hz = static_cast<float>(k) * 8000.0f / kFft;
        if (hz < 150.0f || hz > 3400.0f)
            continue;
        c[i] = m_cross[i] / (m_crossSize[i] + 1e-3f);
        c[(kFft - i) % kFft] = std::conj(c[i]);
    }
    fft(c, true);

    int best = 0;
    double peak = 0.0, sum = 0.0;
    constexpr int kFrom = -400, kTo = 3500; // -50 to 437 ms
    for (int lag = kFrom; lag <= kTo; ++lag) {
        const double v = std::abs(c[static_cast<size_t>((lag + kFft) % kFft)].real());
        sum += v;
        if (v > peak) { peak = v; best = lag; }
    }
    const double clear = peak / (sum / (kTo - kFrom + 1));
    const double lag = best * static_cast<double>(kDecimate);
    m_agree = clear > 9.0 && std::abs(lag - m_lastLag) < 200.0 ? m_agree + 1 : (clear > 9.0 ? 1 : 0);
    m_lastLag = lag;
    if (m_agree < 2) {
        m_heard = std::max(0, m_heard - 1);
        return;
    }
    m_heard = kBelieved;

    // Well inside the window: leave it, a jump costs a second of relearning.
    if (lag >= 48.0 && lag <= 2400.0)
        return;
    const double before = m_setpoint;
    m_setpoint = std::clamp(m_setpoint + lag - kLead, 96.0, 48000.0);
    if (std::abs(m_setpoint - before) < 48.0)
        return;
    m_read -= m_setpoint - before;
    m_jumped = true;
    m_agree = 0;
    // The stored reference has moved too.
    m_micLow.clear();
    m_refLow.clear();
    std::fill(m_cross.begin(), m_cross.end(), std::complex<float>{});
    std::fill(m_crossSize.begin(), m_crossSize.end(), 0.0f);
}
