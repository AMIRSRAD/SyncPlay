#include "mic_chain.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <opus/opus.h>
#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>

namespace {
constexpr int kBlock = 480;                 // speexdsp works in 10 ms steps: less delay, faster learning
constexpr int kTail = 48000 * 160 / 1000;   // echoes up to 160 ms after the reference
constexpr int kHangFrames = 20;             // 400 ms: a breath between words does not cut the voice
constexpr size_t kPreRoll = 4;              // 80 ms: the soft start of a word comes before its pitch
}

void MicChain::EchoFree::operator()(SpeexEchoState_* s) const { speex_echo_state_destroy(s); }
void MicChain::NoiseFree::operator()(SpeexPreprocessState_* s) const { speex_preprocess_state_destroy(s); }
void MicChain::EncoderFree::operator()(OpusEncoder* e) const { opus_encoder_destroy(e); }

MicChain::MicChain() : m_clean(kFrame), m_low(kFrame / 6 * 2) {
    m_noise.reset(speex_preprocess_state_init(kBlock, 48000));
    rebuildEcho();
    int error = 0;
    m_encoder.reset(opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &error));
    if (m_encoder) {
        auto* e = m_encoder.get();
        opus_encoder_ctl(e, OPUS_SET_BITRATE(28000));
        opus_encoder_ctl(e, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
        opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(1));
        opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(20)); // a better copy of the packet before, same size
        opus_encoder_ctl(e, OPUS_SET_DTX(1));
        opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(8));
    }
    setOptions(m_options);
}

MicChain::~MicChain() = default;

void MicChain::rebuildEcho() {
    speex_preprocess_ctl(m_noise.get(), SPEEX_PREPROCESS_SET_ECHO_STATE, nullptr);
    m_echo.reset(speex_echo_state_init(kBlock, kTail));
    spx_int32_t rate = 48000;
    speex_echo_ctl(m_echo.get(), SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
}

void MicChain::setOptions(const Options& o) {
    m_options = o;
    auto* p = m_noise.get();
    // The canceller's leftovers are removed by the noise remover, so it also runs when only
    // echo removal is wanted, told to leave noise alone.
    spx_int32_t on = 1, off = 0, noiseDb = o.noise ? -20 : 0;
    speex_preprocess_ctl(p, SPEEX_PREPROCESS_SET_DENOISE, o.noise || o.echo ? &on : &off);
    speex_preprocess_ctl(p, SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &noiseDb);
    speex_preprocess_ctl(p, SPEEX_PREPROCESS_SET_AGC, &off);
}

// How well the last 40 ms repeat themselves at the pitch of a human voice, 0..1. Keys, clicks
// and hiss do not.
float MicChain::pitched() {
    std::move(m_low.begin() + kFrame / 6, m_low.end(), m_low.begin());
    for (int i = 0; i < kFrame / 6; ++i) { // 8 kHz is plenty
        float sum = 0.0f;
        for (int k = 0; k < 6; ++k)
            sum += m_clean[static_cast<size_t>(i * 6 + k)];
        m_low[m_low.size() - kFrame / 6 + static_cast<size_t>(i)] = sum / (6.0f * 32768.0f);
    }
    constexpr int kWindow = 200, kFrom = 20, kTo = 114; // 400 to 70 Hz
    const float* x = m_low.data() + m_low.size() - kWindow - kTo;
    float best = 0.0f;
    for (int lag = kFrom; lag <= kTo; ++lag) {
        float xy = 0.0f, xx = 1e-7f, yy = 1e-7f;
        for (int i = 0; i < kWindow; ++i) {
            xy += x[i] * x[i + lag]; xx += x[i] * x[i]; yy += x[i + lag] * x[i + lag];
        }
        best = std::max(best, xy / std::sqrt(xx * yy));
    }
    return best;
}

// Is somebody talking? Sets m_hang, the frames the microphone stays open from here.
void MicChain::listen(float probability, float peak, float power, bool onlyEcho) {
    const float pitch = pitched();
    if (m_options.threshold > 0.0) {
        if (peak >= static_cast<float>(m_options.threshold))
            m_hang = kHangFrames;
        else if (m_hang > 0)
            --m_hang;
        return;
    }
    // The background drops quickly and rises slowly, so speech does not become background.
    const bool voiced = pitch > 0.6f;
    if (m_frames < 25) { // the first half second: whatever hums now is the background
        ++m_frames;
        if (!voiced)
            m_floor = std::max(m_floor, power);
    }
    m_floor = power < m_floor ? 0.8f * m_floor + 0.2f * power : std::min(m_floor * (voiced ? 1.002f : 1.01f) + 1e-7f, 0.05f);
    const bool voice = !onlyEcho && probability > 0.4f && power > std::max(m_floor * 2.5f, 0.0012f); // -58 dB
    // A voice needs two frames to be believed, three while the film is in the microphone.
    // A whisper has no pitch and needs longer.
    const float step = m_removed > kFrame * 100.0 ? 0.7f : 1.0f;
    m_evidence = std::clamp(m_evidence + (voice && voiced ? step : voice && power > m_floor * 4.0f ? 0.25f : -0.1f), 0.0f, 2.5f);
    if (m_evidence >= 2.0f && voice)
        m_hang = voiced ? kHangFrames : std::max(m_hang, kHangFrames / 2);
    else if (m_hang > 0)
        --m_hang;
}

void MicChain::process(const int16_t* mic, const int16_t* reference, bool referenceJumped, bool echoHeard, bool muted) {
    m_out.clear();
    // Rumble below 90 Hz carries no speech and upsets everything after it.
    static const float a = [] {
        const float rc = 1.0f / (2.0f * 3.14159265f * 90.0f), dt = 1.0f / 48000.0f;
        return rc / (rc + dt);
    }();
    int16_t in[kFrame];
    for (int i = 0; i < kFrame; ++i) {
        const float x = mic[i];
        const float y = a * (m_hp[1] + x - m_hp[0]);
        m_hp[0] = x; m_hp[1] = y;
        const float z = a * (m_hp[3] + y - m_hp[2]);
        m_hp[2] = y; m_hp[3] = z;
        in[i] = static_cast<int16_t>(std::clamp(z, -32768.0f, 32767.0f));
    }

    const bool cancel = m_options.echo && reference;
    if (cancel && referenceJumped) {
        speex_echo_state_reset(m_echo.get());
        m_leak = 1.0f;
    }
    int peak = 0;
    double power = 0.0, removed = 0.0, left = 0.0;
    spx_int32_t probability = 0;
    for (int b = 0; b < kFrame; b += kBlock) {
        int16_t* out = m_clean.data() + b;
        if (cancel)
            speex_echo_cancellation(m_echo.get(), in + b, reference + b, out);
        if (cancel && echoHeard) {
            for (int i = 0; i < kBlock; ++i) {
                const double gone = in[b + i] - out[i];
                removed += gone * gone;
                left += static_cast<double>(out[i]) * out[i];
            }
        } else {
            std::memcpy(out, in + b, kBlock * sizeof(int16_t));
        }
        for (int i = 0; i < kBlock; ++i)
            peak = std::max(peak, std::abs(static_cast<int>(out[i])));
        speex_preprocess_ctl(m_noise.get(), SPEEX_PREPROCESS_SET_ECHO_STATE, cancel && echoHeard ? m_echo.get() : nullptr);
        speex_preprocess_run(m_noise.get(), out);
        spx_int32_t p = 0;
        speex_preprocess_ctl(m_noise.get(), SPEEX_PREPROCESS_GET_PROB, &p);
        probability = std::max(probability, p);
        for (int i = 0; i < kBlock; ++i)
            power += static_cast<double>(out[i]) * out[i];
    }
    const float level = static_cast<float>(peak) / 32768.0f;
    m_level = std::max(level, m_level * 0.75f);
    const float rms = static_cast<float>(std::sqrt(power / kFrame) / 32768.0);

    // The canceller always leaves a share of the echo behind. Only what is clearly more than that
    // is somebody in the room and not an actor in the film.
    bool onlyEcho = false;
    m_removed = 0.5 * (m_removed + removed);
    m_left = 0.5 * (m_left + left);
    if (cancel && echoHeard && m_removed > kFrame * 100.0) { // else there is no echo to speak of
        m_share = static_cast<float>(std::sqrt(m_left / m_removed));
        onlyEcho = m_share < std::clamp(4.0f * m_leak, 0.35f, 1.5f);
        m_leak = m_share < m_leak ? 0.9f * m_leak + 0.1f * m_share : std::min(m_leak * 1.002f, 1.0f);
    }

    const bool wasOpen = m_open;
    listen(static_cast<float>(probability) / 100.0f, level, rms, onlyEcho);
    if (muted) {
        m_hang = 0;
        m_evidence = 0.0f;
    }
    m_open = m_hang > 0;

    // One level for everybody: soft voices up, loud ones down, never the background.
    if (m_options.gain) {
        if (m_open && m_hang >= kHangFrames - 1 && rms > 0.0012f) { // while a voice is heard, not in its pauses
            m_loudness = m_loudness <= 0.0f ? rms : m_loudness + (rms > m_loudness ? 0.10f : 0.02f) * (rms - m_loudness);
            const float wanted = std::clamp(0.10f / std::max(m_loudness, 1e-4f), 0.35f, 8.0f); // speech at -20 dB
            m_gain *= std::clamp(wanted / m_gain, 0.93f, 1.03f);
        }
    } else {
        m_gain = 1.0f;
    }
    // Applied last, with the peaks bent rather than cut.
    std::vector<int16_t> frame(kFrame);
    for (int i = 0; i < kFrame; ++i) {
        float x = static_cast<float>(m_clean[static_cast<size_t>(i)]) / 32768.0f * m_gain;
        if (const float s = std::abs(x); s > 0.6f)
            x = std::copysign(0.6f + 0.38f * std::tanh((s - 0.6f) / 0.38f), x);
        frame[static_cast<size_t>(i)] = static_cast<int16_t>(x * 32767.0f);
    }

    const auto ramp = [](std::vector<int16_t>& f, float from, float to) {
        for (int i = 0; i < kFrame; ++i)
            f[static_cast<size_t>(i)] = static_cast<int16_t>(f[static_cast<size_t>(i)] * (from + (to - from) * static_cast<float>(i) / kFrame));
    };
    if (m_open) {
        if (!wasOpen) {
            for (auto& p : m_past)
                m_out.push_back({std::move(p), false});
            m_past.clear();
            m_out.push_back({frame, false});
            ramp(m_out.front().pcm, 0.0f, 1.0f);
        } else {
            m_out.push_back({frame, false});
        }
    } else if (wasOpen) {
        m_out.push_back({frame, true});
        ramp(m_out.back().pcm, 1.0f, 0.0f);
    }
    // Nothing said while muted may leave later.
    if (muted) {
        m_past.clear();
    } else if (!m_open) {
        m_past.push_back(std::move(frame));
        if (m_past.size() > kPreRoll)
            m_past.erase(m_past.begin());
    }
}

void MicChain::encode(const Out& frame, const std::function<void(std::vector<uint8_t>)>& send) {
    if (!m_encoder || frame.pcm.size() != kFrame)
        return;
    std::vector<uint8_t> packet(400);
    const int n = opus_encode(m_encoder.get(), frame.pcm.data(), kFrame, packet.data(), static_cast<opus_int32>(packet.size()));
    if (n > 2) {
        packet.resize(static_cast<size_t>(n));
        send(std::move(packet));
        m_resting = false;
    }
    // Opus itself calls it silence, or the sentence is over: say so once, then keep quiet.
    if ((n <= 2 || frame.last) && !m_resting) {
        m_resting = true;
        send(endMark());
    }
}

// A valid Opus packet with nothing in it: 20 ms, mono, no data.
std::vector<uint8_t> MicChain::endMark() {
    return {0x48};
}
