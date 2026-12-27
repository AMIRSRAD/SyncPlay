#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "echo_reference.h"

struct SpeexEchoState_;
struct SpeexPreprocessState_;
struct OpusEncoder;

// The microphone's way out, 20 ms at a time: echo off, noise off, "is somebody speaking?",
// level, Opus. Runs on the voice worker; no devices and no threads of its own.
class MicChain {
public:
    static constexpr int kFrame = 960;

    struct Options {
        double threshold = 0.0;      // 0 = automatic
        bool noise = true, echo = true, gain = true;
    };
    MicChain();
    ~MicChain();
    void setOptions(const Options& o);

    // `reference`: what the speaker played, lined up (EchoReference), or null.
    // referenceJumped: its delay just changed. echoHeard: the microphone hears the speaker.
    void process(const int16_t* mic, const int16_t* reference, bool referenceJumped, bool echoHeard, bool muted);

    // After process(): frames to send now, oldest first (a few when a sentence begins, so its
    // first sound is not cut off). Empty in silence.
    struct Out { std::vector<int16_t> pcm; bool last = false; };
    const std::vector<Out>& out() const { return m_out; }

    // Opus for one Out: a packet, or nothing in silence. A burst ends with a one-byte mark.
    void encode(const Out& frame, const std::function<void(std::vector<uint8_t>)>& send);
    static std::vector<uint8_t> endMark();

    float level() const { return m_level; }  // peak without echo, before noise and gain, 0..1
    bool open() const { return m_open; }
    const std::vector<int16_t>& cleaned() const { return m_clean; }

private:
    void rebuildEcho();
    float pitched();
    void listen(float probability, float peak, float power, bool onlyEcho);

    struct EchoFree { void operator()(SpeexEchoState_* s) const; };
    struct NoiseFree { void operator()(SpeexPreprocessState_* s) const; };
    struct EncoderFree { void operator()(OpusEncoder* e) const; };
    std::unique_ptr<SpeexEchoState_, EchoFree> m_echo;
    std::unique_ptr<SpeexPreprocessState_, NoiseFree> m_noise;
    std::unique_ptr<OpusEncoder, EncoderFree> m_encoder;

    Options m_options;
    float m_hp[4] = {};
    std::vector<int16_t> m_clean;
    std::vector<float> m_low;    // the last 40 ms at 8 kHz
    std::vector<std::vector<int16_t>> m_past; // the frames before this one
    std::vector<Out> m_out;
    float m_level = 0.0f;
    float m_floor = 1e-4f;       // background level (rms) after noise removal
    float m_evidence = 0.0f;
    float m_leak = 1.0f;         // what the echo canceller leaves, against what it removes
    float m_share = 1.0f;
    double m_removed = 0.0, m_left = 0.0;
    int m_hang = 0, m_frames = 0;
    bool m_open = false;
    float m_gain = 1.0f;
    float m_loudness = 0.0f;
    bool m_resting = false;      // the encoder said "silence" and the peer was told
};
