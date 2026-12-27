#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

struct OpusDecoder;

// One friend's voice: takes packets as the network delivers them (late, in bursts, out of
// order, not at all) and gives an even stream, 20 ms at a time.
//
// - Sequence numbers count packets, not time: a gap means loss, never silence. A packet of
//   1-2 bytes ends a burst of speech.
// - The delay is kept just long enough for the jitter seen lately, 40-100 ms. While packets get
//   lost it is one packet longer, because the copy of a lost one travels in the next.
// - After a hiccup the extra delay is removed: a lot at once by skipping, a little by
//   leaving out single pitch periods, which is not heard. The same evens out clock drift.
// - Not thread-safe; times are milliseconds of any steady clock.
class JitterBuffer {
public:
    static constexpr int kFrame = 960; // 20 ms at 48 kHz
    static constexpr double kFrameMs = 20.0;
    static constexpr double kMinDelay = 40.0, kMaxDelay = 100.0;

    enum class Codec { Opus, Pcm };
    explicit JitterBuffer(Codec codec = Codec::Opus);
    ~JitterBuffer();

    void push(uint16_t seq, const uint8_t* data, size_t size, double now);
    // 1.x peers: blocks of any size, always in order.
    void pushPcm(const uint8_t* data, size_t bytes, double now);
    // Always fills 960 samples. False when there is nothing to hear (out is silence).
    bool pull(float* out, double now);

    double targetDelay() const { return m_target; }
    double delay() const { return m_delay; }     // what the voice waits here right now, ms
    double bufferedMs() const;
    struct Stats { uint64_t played = 0, concealed = 0, recovered = 0, late = 0, skipped = 0, shortened = 0, stretched = 0; };
    const Stats& stats() const { return m_stats; }

private:
    struct Packet { int64_t seq; double arrival; uint32_t burst; std::vector<uint8_t> data; };
    enum class State { Idle, Filling, Playing };

    void insert(int64_t seq, const uint8_t* data, size_t size, double now);
    void noteArrival(int64_t seq, double now);
    void aim();                    // sets the target from jitter and loss
    void beginBurst(int64_t firstSeq, double since);
    double baseTransit() const;
    void decodeNext(double now);
    void conceal();
    void madeUp(float* out);       // 20 ms of what the voice might have done next
    void blendNext();              // the next frame follows a cut: smooth it
    void decode(const std::vector<uint8_t>& data, bool fec);
    void append(const float* pcm, int n);
    void skipTo(double excessMs);
    bool shorten();
    bool stretch();
    int bestLag(const float* p, int minLag, int maxLag, int window, float* score) const;

    Codec m_codec;
    struct DecoderFree { void operator()(OpusDecoder* d) const; };
    std::unique_ptr<OpusDecoder, DecoderFree> m_decoder;
    std::deque<Packet> m_packets;  // sorted by seq
    std::vector<uint8_t> m_pcmPart; // 1.x: less than one frame
    int64_t m_pcmSeq = 0;

    State m_state = State::Idle;
    int64_t m_next = -1;           // next packet to play
    int64_t m_highest = -1;
    int64_t m_burstEnd = -1;       // the end mark, not played itself
    int m_missing = 0;             // frames concealed in a row
    double m_fillSince = 0.0, m_lastArrival = -1e9;
    bool m_fadeIn = false;
    std::vector<float> m_blend;    // fades out under the start of the next frame

    // Arrival times against the sequence, to tell jitter from drift.
    std::array<double, 128> m_transit{};
    int m_transitCount = 0, m_transitAt = 0;
    uint32_t m_burst = 0;          // of the newest packet; the clock above belongs to it
    std::array<float, 32> m_histogram{}; // of 10 ms
    double m_jitter = kMinDelay, m_loss = 0.0; // wanted against jitter alone; share lost lately
    double m_target = kMinDelay, m_delay = kMinDelay;
    int m_sinceStretch = 0;

    std::vector<float> m_pcm;      // decoded, not yet played
    size_t m_pcmAt = 0;
    std::vector<float> m_history;  // last 40 ms given out, for concealing PCM
    Stats m_stats;
};
