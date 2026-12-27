// Group voice without a sound card: the parts run on simulated time, the engine on pretend
// devices. Nothing is played, no real microphone or speaker is ever opened.
// Usage: voice_tests [part of a test name] [--wav speech.wav] [--film other.wav]
// (48 kHz mono s16, to try real speech; the second is an actor in the film, somebody else)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <numbers>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "src/voice/echo_reference.h"
#include "src/voice/jitter_buffer.h"
#include "src/voice/mic_chain.h"
#include "src/voice/voice_engine.h"
#include "src/voice/voice_io.h"
#include "src/voice/voice_mixer.h"
#include "voice/voice_fakes.h"

using namespace std::chrono_literals;

static int g_failed = 0;
#define CHECK(cond) \
    do { const bool ok = (cond); std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", #cond); \
         if (!ok) ++g_failed; } while (0)

// ---------- signals ----------
static Samples hum(double seconds, unsigned seed, float rms) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> n(0.0f, 1.0f);
    Samples s(static_cast<size_t>(seconds * 48000));
    float low = 0.0f;
    for (float& x : s) { low += 0.15f * (n(rng) - low); x = low * rms * 3.4f; }
    return s;
}

// Music, effects and somebody else talking.
static Samples g_filmWav; // the actor, with --film; must be somebody else than --wav
static Samples film(double seconds, unsigned seed, float loudness = 0.25f) {
    std::swap(g_wav, g_filmWav);
    Samples s = speech(seconds, seed + 77, loudness * 0.7f);
    std::swap(g_wav, g_filmWav);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::normal_distribution<double> n(0.0, 1.0);
    double notes[4] = {110, 165, 220, 277}, hit = 0.0;
    for (size_t i = 0; i < s.size(); ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        if (i % 24000 == 0) { for (double& f : notes) f = 90.0 * std::pow(2.0, std::floor(u(rng) * 30) / 12.0); hit = 1.0; }
        hit *= 0.9997;
        double x = n(rng) * 0.15 * hit;
        for (const double f : notes)
            for (int h = 1; h < 6; ++h)
                x += 0.05 / h * std::sin(2 * kPi * f * h * t);
        s[i] += static_cast<float>(x) * loudness;
    }
    return s;
}

static double rmsOf(const float* p, size_t n) {
    double e = 0.0;
    for (size_t i = 0; i < n; ++i) e += static_cast<double>(p[i]) * p[i];
    return std::sqrt(e / static_cast<double>(std::max<size_t>(1, n)));
}
static double db(double x) { return 20.0 * std::log10(std::max(x, 1e-9)); }

// Log band levels every 10 ms, 0-8 kHz: what an ear would compare.
static std::vector<std::array<float, 16>> spectrum(const Samples& s) {
    constexpr int N = 1024;
    std::vector<std::array<float, 16>> out;
    std::vector<std::complex<float>> a(N);
    for (size_t at = 0; at + N <= s.size(); at += 480) {
        for (int i = 0; i < N; ++i)
            a[static_cast<size_t>(i)] = s[at + static_cast<size_t>(i)] * static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * i / N));
        for (size_t i = 1, j = 0; i < N; ++i) {
            size_t bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(a[i], a[j]);
        }
        for (size_t len = 2; len <= N; len <<= 1) {
            const std::complex<float> step = std::polar(1.0f, static_cast<float>(-2 * kPi / static_cast<double>(len)));
            for (size_t i = 0; i < N; i += len) {
                std::complex<float> w = 1.0f;
                for (size_t k = 0; k < len / 2; ++k, w *= step) {
                    const auto x = a[i + k], y = a[i + k + len / 2] * w;
                    a[i + k] = x + y; a[i + k + len / 2] = x - y;
                }
            }
        }
        std::array<float, 16> bands{};
        for (int b = 0; b < 16; ++b) {
            const int from = static_cast<int>(2 + 1.2 * b + 0.62 * b * b), to = std::max(from + 1, static_cast<int>(2 + 1.2 * (b + 1) + 0.62 * (b + 1) * (b + 1)));
            float e = 1e-7f;
            for (int k = from; k < to; ++k) e += std::norm(a[static_cast<size_t>(k)]);
            bands[static_cast<size_t>(b)] = 10.0f * std::log10(e / static_cast<float>(to - from) + 1e-3f);
        }
        out.push_back(bands);
    }
    return out;
}

// Average difference in dB where `ref` is speaking. The best shift is looked up again every
// 0.5 s, because the buffer may move the voice in time.
static double distortion(const Samples& ref, const Samples& got, int maxShiftFrames = 25) {
    const auto a = spectrum(ref), b = spectrum(got);
    double total = 0.0; int count = 0;
    for (size_t at = 0; at + 50 < a.size(); at += 50) {
        double best = 1e18; int n = 0;
        for (int shift = -5; shift <= maxShiftFrames; ++shift) {
            double d = 0.0; int c = 0;
            for (size_t i = at; i < at + 50; ++i) {
                float loud = -99.0f;
                for (const float v : a[i]) loud = std::max(loud, v);
                if (loud < 0.0f) continue;
                const auto j = static_cast<ptrdiff_t>(i) + shift;
                ++c;
                for (size_t k = 0; k < 16; ++k)
                    d += std::abs(std::max(a[i][k], -15.0f) - (j >= 0 && j < static_cast<ptrdiff_t>(b.size()) ? std::max(b[static_cast<size_t>(j)][k], -15.0f) : -15.0f)) / 16.0;
            }
            if (c && d / c < best) { best = d / c; n = c; }
        }
        if (n) { total += best * n; count += n; }
    }
    return count ? total / count : 0.0;
}

// ---------- sender and receiver on simulated time ----------
struct Packet { double at; uint16_t seq; std::vector<uint8_t> data; };

// Runs speech through the microphone chain. `at` = when the packet leaves, in ms.
static std::vector<Packet> sendAll(const Samples& s, MicChain& chain, double msPerFrame = 20.0, Samples* clean = nullptr) {
    std::vector<Packet> out;
    uint16_t seq = 65000; // the counter wraps early in every test
    for (size_t f = 0; (f + 1) * F <= s.size(); ++f) {
        chain.process(pcm(s, f * F).data(), nullptr, false, false, false);
        for (const auto& frame : chain.out()) {
            if (clean)
                for (const int16_t x : frame.pcm) clean->push_back(static_cast<float>(x) / 32768.0f);
            chain.encode(frame, [&](std::vector<uint8_t> p) { out.push_back({static_cast<double>(f + 1) * msPerFrame, seq++, std::move(p)}); });
        }
    }
    return out;
}

struct Received { Samples sound; double worstDelay = 0.0, endDelay = 0.0; JitterBuffer::Stats stats; };
static Received receiveAll(std::vector<Packet> arrivals, double totalMs, const std::function<void(double, double)>& watch = {}) {
    std::stable_sort(arrivals.begin(), arrivals.end(), [](const Packet& a, const Packet& b) { return a.at < b.at; });
    JitterBuffer jb;
    Received r;
    size_t next = 0;
    float out[F];
    for (double now = 7.0; now < totalMs; now += 20.0) {
        for (; next < arrivals.size() && arrivals[next].at <= now; ++next)
            jb.push(arrivals[next].seq, arrivals[next].data.data(), arrivals[next].data.size(), arrivals[next].at);
        const bool heard = jb.pull(out, now);
        r.sound.insert(r.sound.end(), out, out + F);
        if (heard) {
            r.worstDelay = std::max(r.worstDelay, jb.delay());
            r.endDelay = jb.delay();
        }
        if (watch) watch(now, jb.delay());
    }
    r.stats = jb.stats();
    return r;
}

static void testLoss() {
    Samples s = speech(40, 1);
    std::fill(s.end() - 48000, s.end(), 0.0f); // a recording may stop in the middle of a word
    MicChain chain;
    const auto sent = sendAll(s, chain);
    size_t bytes = 0;
    for (const auto& p : sent) bytes += p.data.size();
    std::printf("  40 s of speech with pauses: %zu packets, %.1f kbit/s on average\n", sent.size(), static_cast<double>(bytes) * 8 / 40000);
    const auto clean = receiveAll(sent, 41000);
    std::printf("  no loss: %.2f dB from the original, concealed %llu\n", distortion(s, clean.sound),
                static_cast<unsigned long long>(clean.stats.concealed));
    CHECK(clean.stats.concealed == 0 && clean.stats.skipped == 0);
    double holesDb = 0.0; // the same jitter and 20 % of the frames simply missing
    double worst[4] = {};
    int row = 0;
    for (const int loss : {0, 5, 10, 20}) {
        std::mt19937 rng(static_cast<unsigned>(loss));
        std::vector<Packet> net;
        for (auto p : sent) {
            if (static_cast<int>(rng() % 100) < loss) continue;
            p.at += 30.0 + static_cast<double>(rng() % 45); // up to 45 ms of jitter: overtaking is common
            net.push_back(std::move(p));
        }
        const auto r = receiveAll(net, 41500);
        const double d = distortion(clean.sound, r.sound);
        if (loss) worst[row++] = d;
        std::mt19937 dice(5);
        Samples holes = r.sound;
        for (size_t f = 0; loss == 0 && (f + 1) * F <= holes.size(); ++f)
            if (dice() % 100 < 20) std::fill_n(holes.begin() + static_cast<ptrdiff_t>(f * F), F, 0.0f);
        if (loss == 0) holesDb = distortion(clean.sound, holes);
        std::printf("  %2d %% loss, 45 ms jitter, reordering: %.2f dB from the lossless call; repaired %llu, concealed %llu, late %llu, delay at most %.0f ms\n",
                    loss, d, static_cast<unsigned long long>(r.stats.recovered), static_cast<unsigned long long>(r.stats.concealed),
                    static_cast<unsigned long long>(r.stats.late), r.worstDelay);
        CHECK(r.worstDelay < 170.0);
        CHECK(loss == 0 || r.stats.recovered > 0);
    }
    std::printf("  for scale, 20 %% loss with nothing repaired: %.2f dB\n", holesDb);
    CHECK(worst[0] < 0.6 * holesDb);
    CHECK(worst[1] < 0.6 * holesDb);
    CHECK(worst[2] < 0.8 * holesDb);
}

static void testHiccup() {
    const Samples s = speech(30, 2, 0.25f, false);
    MicChain chain;
    auto sent = sendAll(s, chain);
    for (auto& p : sent)
        if (p.at > 10000 && p.at < 10900) p.at = 10900 + 0.01 * (p.at - 10000); // 0.9 s stall, then all at once
    double after = 0.0, before = 0.0;
    const auto r = receiveAll(sent, 30000, [&](double now, double delay) {
        if (now > 9000 && now < 10000) before = std::max(before, delay);
        if (now > 12500) after = std::max(after, delay);
    });
    std::printf("  delay before the stall %.0f ms, from 1.6 s after it at most %.0f ms; skipped %llu packets\n", before, after,
                static_cast<unsigned long long>(r.stats.skipped));
    CHECK(r.stats.skipped > 0);
    CHECK(after < 130.0);

    // The way gets longer for good (another route): must settle, not cut out for ever.
    sent = sendAll(s, chain);
    for (auto& p : sent) if (p.at > 10000) p.at += 300;
    const auto moved = receiveAll(sent, 30300);
    std::printf("  300 ms longer way: concealed %llu, skipped %llu, delay in the end %.0f ms\n",
                static_cast<unsigned long long>(moved.stats.concealed), static_cast<unsigned long long>(moved.stats.skipped), moved.endDelay);
    CHECK(moved.stats.concealed < 40 && moved.stats.skipped < 20);
    CHECK(moved.endDelay < 80.0);
}

static void testDrift() {
    for (const double ppm : {-300.0, 300.0}) {
        // Nobody ever breathes: the worst case, because a pause would reset everything.
        Samples s = speech(60, 3, 0.25f, false);
        const Samples room = hum(60, 33, 0.01f);
        for (size_t i = 0; i < s.size(); ++i) s[i] += room[i];
        MicChain chain;
        chain.setOptions({1e-6, false, false, false});
        const double frameMs = 20.0 / (1.0 + ppm / 1e6);
        const auto minuteOf = sendAll(s, chain, frameMs);
        std::vector<Packet> sent;
        double offset = 0.0;
        uint16_t seq = 0;
        for (int minute = 0; minute < 10; ++minute) {
            for (auto p : minuteOf) { p.at += offset; p.seq = seq++; sent.push_back(std::move(p)); }
            offset += 60000.0 * frameMs / 20.0;
        }
        double early = 0.0, late = 0.0; int n1 = 0, n2 = 0; double peak = 0.0;
        const auto r = receiveAll(sent, offset, [&](double now, double delay) {
            if (now > 30000 && now < 90000) { early += delay; ++n1; }
            if (now > offset - 60000) { late += delay; ++n2; }
            if (now > 5000) peak = std::max(peak, delay);
        });
        std::printf("  %+.0f ppm for 10 min (%.0f ms apart): delay %.0f ms in minute 1, %.0f ms in minute 10, peak %.0f; shortened %llu, stretched %llu, concealed %llu\n",
                    ppm, std::abs(ppm) * 0.6, early / n1, late / n2, peak, static_cast<unsigned long long>(r.stats.shortened),
                    static_cast<unsigned long long>(r.stats.stretched), static_cast<unsigned long long>(r.stats.concealed));
        CHECK(std::abs(late / n2 - early / n1) < 10.0);
        CHECK(peak < 90.0);
        CHECK(r.stats.concealed + r.stats.skipped < 10);
    }
}

static void testMixer() {
    std::vector<Samples> people;
    for (unsigned i = 0; i < 3; ++i) people.push_back(speech(20, 10 + i, 0.48f, false));
    VoiceMixer mixer;
    int top = 0; size_t limit = 0; double in = 0.0, out = 0.0; float raw = 0.0f; int step = 0; int16_t last = 0;
    for (size_t f = 0; f < 1000; ++f) {
        mixer.begin();
        for (const auto& p : people) mixer.add(p.data() + f * F);
        for (size_t i = 0; i < F; ++i) {
            const float x = people[0][f * F + i] + people[1][f * F + i] + people[2][f * F + i];
            raw = std::max(raw, std::abs(x)); in += static_cast<double>(x) * x;
        }
        int16_t o[F];
        mixer.finish(1.0f, o);
        for (const int16_t x : o) {
            top = std::max(top, std::abs(int{x}));
            limit += std::abs(int{x}) >= 32700;
            step = std::max(step, std::abs(x - last)); last = x;
            out += static_cast<double>(x) * x / 1e9;
        }
    }
    std::printf("  three loud voices: plain sum would peak at %.2f of full scale, mixed peak %.2f, samples at the limit %zu\n", raw, top / 32767.0, limit);
    CHECK(raw > 1.1f);
    CHECK(top < 32700);
    CHECK(limit == 0);
}

static double run(MicChain& c, const Samples& s, size_t* packets = nullptr, size_t* bytes = nullptr) {
    size_t open = 0, frames = 0;
    for (size_t f = 0; (f + 1) * F <= s.size(); ++f, ++frames) {
        c.process(pcm(s, f * F).data(), nullptr, false, false, false);
        open += c.open();
        for (const auto& o : c.out())
            c.encode(o, [&](std::vector<uint8_t> p) { if (packets) ++*packets; if (bytes) *bytes += p.size(); });
    }
    return static_cast<double>(open) / static_cast<double>(frames);
}

static void testSilence() {
    struct { const char* name; Samples s; } quiet[] = {
        {"digital silence", Samples(48000 * 60, 0.0f)}, {"quiet room (-65 dB)", hum(60, 4, 0.00056f)}, {"loud fan (-42 dB)", hum(60, 5, 0.008f)}};
    for (auto& q : quiet) {
        MicChain c;
        size_t packets = 0, bytes = 0;
        run(c, q.s, &packets, &bytes);
        std::printf("  1 min of %s: %zu packets, %zu bytes\n", q.name, packets, bytes);
        CHECK(packets < 60);
    }
    // Speech over the fan opens it, from its first sound on.
    Samples s = speech(30, 6, 0.2f), fan = hum(30, 7, 0.004f);
    size_t loudFrames = 0, sentFrames = 0;
    MicChain c;
    std::vector<char> loud, sent;
    for (size_t i = 0; i < s.size(); ++i) fan[i] += s[i];
    for (size_t f = 0; (f + 1) * F <= s.size(); ++f) {
        loud.push_back(rmsOf(s.data() + f * F, F) > 0.01);
        c.process(pcm(fan, f * F).data(), nullptr, false, false, false);
        sent.push_back(0);
        for (size_t k = 0; k < c.out().size(); ++k) sent[f - k] = 1; // pre-roll
    }
    for (size_t f = 50; f < loud.size(); ++f) { loudFrames += loud[f]; sentFrames += loud[f] && sent[f]; }
    std::printf("  speech over a fan: %.1f %% of the spoken frames sent\n", 100.0 * static_cast<double>(sentFrames) / static_cast<double>(loudFrames));
    CHECK(static_cast<double>(sentFrames) > 0.97 * static_cast<double>(loudFrames));

    // Typing: clicks alone must not go out.
    Samples keys(48000 * 30, 0.0f);
    std::mt19937 rng(8);
    for (size_t at = 10000; at + 2000 < keys.size(); at += 6000 + rng() % 9000)
        for (size_t i = 0; i < 400; ++i) keys[at + i] = 0.25f * std::exp(-static_cast<float>(i) / 60.0f) * (static_cast<float>(rng() % 2001) / 1000.0f - 1.0f);
    MicChain k;
    const double share = run(k, keys);
    std::printf("  typing: microphone open %.1f %% of the time\n", share * 100);
    CHECK(share < 0.25);

    // The manual threshold wins over the automatic one, and mute over both.
    MicChain t;
    t.setOptions({0.1, true, true, true});
    const auto withPeak = [](float peak) {
        Samples s = speech(20, 9);
        float most = 0.0f;
        for (const float x : s) most = std::max(most, std::abs(x));
        for (float& x : s) x *= peak / most;
        return s;
    };
    const double low = run(t, withPeak(0.06f)), high = run(t, withPeak(0.7f));
    std::printf("  threshold 10 %%: soft voice open %.0f %%, loud voice open %.0f %%\n", low * 100, high * 100);
    CHECK(low < 0.01 && high > 0.5);
    const Samples talk = speech(4, 9, 0.4f, false);
    size_t leaked = 0;
    for (size_t f = 0; f < 200; ++f) {
        t.process(pcm(talk, f * F).data(), nullptr, false, false, f >= 100);
        if (f > 100) leaked += t.out().size();
    }
    CHECK(leaked == 0);
}

static void testGain() {
    double loudness[3]; int n = 0;
    for (const float level : {0.03f, 0.15f, 0.6f}) {
        MicChain c;
        Samples clean;
        const Samples s = speech(25, 12, level);
        sendAll(s, c, 20.0, &clean);
        const size_t from = clean.size() / 2;
        loudness[n] = db(rmsOf(clean.data() + from, clean.size() - from));
        std::printf("  voice at %.0f dB goes out at %.1f dB\n", db(rmsOf(s.data(), s.size())), loudness[n]);
        ++n;
    }
    CHECK(std::abs(loudness[0] - loudness[2]) < 9.0); // 26 dB apart before
}

// ---------- echo ----------
struct EchoCase {
    double delayMs = 40, drift = 0; float echoGain = 0.3f; float voice = 0.0f; bool cancel = true, noise = true; double seconds = 40;
};
struct EchoResult { double inDb, outDb, voiceDistortion; double firstDb; bool heard; double foundMs, ppm; double sentShare; };

// The film goes through a room (direct sound and 80 reflections over 90 ms) into the microphone,
// `drift` ppm between the two sound cards, callbacks up to 3 ms late.
static EchoResult echoRun(const EchoCase& c) {
    const size_t n = static_cast<size_t>(c.seconds * 48000);
    const Samples f = film(c.seconds + 1, 21);
    std::mt19937 rng(22);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::vector<std::pair<size_t, float>> room{{0, 1.0f}};
    for (int i = 0; i < 80; ++i) {
        const double t = 0.09 * u(rng);
        room.push_back({static_cast<size_t>(t * 48000) + 40, static_cast<float>((u(rng) < 0.5 ? -1 : 1) * 0.35 * std::exp(-t / 0.025))});
    }
    Samples wet(f.size(), 0.0f);
    for (const auto& [d, g] : room)
        for (size_t i = d; i < wet.size(); ++i) wet[i] += g * f[i - d];
    const Samples voice = speech(c.seconds, 23, std::max(c.voice, 0.001f));
    const Samples room2 = hum(c.seconds, 24, 0.0006f);
    Samples mic(n, 0.0f), echoOnly(n, 0.0f);
    const double step = 1.0 / (1.0 + c.drift / 1e6);
    for (size_t k = 0; k < n; ++k) {
        const double x = static_cast<double>(k) * step - c.delayMs * 48.0;
        const auto b = static_cast<ptrdiff_t>(std::floor(x));
        if (b < 8 || b + 9 >= static_cast<ptrdiff_t>(wet.size())) continue;
        double v = 0.0;
        for (int j = -7; j <= 8; ++j) {
            const double t = x - static_cast<double>(b + j);
            const double w = std::abs(t) < 8 ? 0.5 + 0.5 * std::cos(kPi * t / 8) : 0.0;
            v += wet[static_cast<size_t>(b + j)] * (std::abs(t) < 1e-9 ? 1.0 : std::sin(kPi * t) / (kPi * t)) * w;
        }
        echoOnly[k] = static_cast<float>(v) * c.echoGain;
    }
    for (size_t k = 0; k < n; ++k) mic[k] = echoOnly[k] + room2[k] + (c.voice > 0 ? voice[k] : 0.0f);

    MicChain chain;
    chain.setOptions({0.0, c.noise, c.cancel, false});
    EchoReference ref;
    Samples cleaned;
    double refDue = 10.0; uint64_t refCount = 0; double refAt = 0.0;
    size_t sent = 0;
    double firstDb = 0.0;
    for (size_t frame = 0; (frame + 1) * F <= n; ++frame) {
        const double now = static_cast<double>((frame + 1) * F) * step / 48.0 + 3.0 * u(rng); // ms
        while (refDue <= now) { // the loopback device hands over 10 ms at a time
            const auto block = pcm(f, refCount, 480);
            ref.push(block.data(), 480);
            refCount += 480;
            refAt = refDue;
            refDue = static_cast<double>(refCount + 480) / 48.0 + 2.0 * u(rng);
        }
        const auto m = pcm(mic, frame * F);
        int16_t r[F];
        const bool have = ref.pull(m.data(), {(frame + 1) * F, static_cast<int64_t>(now * 1e6)}, {refCount, static_cast<int64_t>(refAt * 1e6)}, r);
        chain.process(m.data(), have ? r : nullptr, ref.takeJump(), ref.echoHeard(), false);
        sent += frame > 250 ? chain.out().size() : 0;
        for (const int16_t x : chain.cleaned()) cleaned.push_back(static_cast<float>(x) / 32768.0f);
        if (frame == 199) firstDb = db(rmsOf(mic.data() + 100 * F, 100 * F)) - db(rmsOf(cleaned.data() + 100 * F, 100 * F));
    }
    const size_t half = cleaned.size() / 2;
    EchoResult e{};
    e.inDb = db(rmsOf(mic.data() + half, half));
    e.outDb = db(rmsOf(cleaned.data() + half, half));
    e.firstDb = firstDb;
    e.heard = ref.echoHeard();
    e.foundMs = ref.delayMs();
    e.ppm = ref.driftPpm();
    e.sentShare = static_cast<double>(sent) / (static_cast<double>(n) / F - 250);
    if (c.voice > 0) {
        // Against the same voice through the same chain without any echo.
        MicChain plain;
        plain.setOptions({0.0, c.noise, false, false});
        Samples alone;
        for (size_t frame = 0; (frame + 1) * F <= n; ++frame) {
            Samples v(F);
            for (size_t i = 0; i < F; ++i) v[i] = voice[frame * F + i] + room2[frame * F + i];
            plain.process(pcm(v, 0).data(), nullptr, false, false, false);
            for (const int16_t x : plain.cleaned()) alone.push_back(static_cast<float>(x) / 32768.0f);
        }
        const auto from = static_cast<ptrdiff_t>(half);
        e.voiceDistortion = distortion(Samples(alone.begin() + from, alone.end()), Samples(cleaned.begin() + from, cleaned.end()), 5);
    }
    return e;
}

static void testEcho() {
    std::printf("  film through the room into the microphone, nobody talking:\n");
    double worst = 1e9, worstShare = 0.0;
    for (const EchoCase& c : {EchoCase{25}, EchoCase{60}, EchoCase{280}, EchoCase{40, 60}, EchoCase{40, -120}}) {
        const auto r = echoRun(c);
        std::printf("    %3.0f ms, %+4.0f ppm: %.1f dB -> %.1f dB, reduced by %.1f dB (%.1f dB after 2-4 s); delay used %.0f ms, clock %+.0f ppm; sent %.1f %% of the time\n",
                    c.delayMs, c.drift, r.inDb, r.outDb, r.inDb - r.outDb, r.firstDb, r.foundMs, r.ppm, r.sentShare * 100);
        worst = std::min(worst, r.inDb - r.outDb);
        worstShare = std::max(worstShare, r.sentShare);
        if (c.drift != 0.0) CHECK(std::abs(r.ppm + c.drift) < 25.0);
    }
    CHECK(worst > 20.0);
    CHECK(worstShare < 0.08);
    EchoCase off{60}; off.cancel = false;
    const auto without = echoRun(off);
    std::printf("    without echo removal: reduced by %.1f dB, sent %.1f %% of the time\n", without.inDb - without.outDb, without.sentShare * 100);

    EchoCase both{60}; both.voice = 0.25f;
    const auto talk = echoRun(both);
    EchoCase bothOff = both; bothOff.cancel = false;
    const auto talkOff = echoRun(bothOff);
    std::printf("  talking over the film: voice differs by %.2f dB from the voice alone (%.2f dB without echo removal)\n", talk.voiceDistortion, talkOff.voiceDistortion);
    std::printf("    microphone open %.0f %% of the time, %.0f %% without echo removal\n", talk.sentShare * 100, talkOff.sentShare * 100);
    CHECK(talk.voiceDistortion < talkOff.voiceDistortion);
    EchoCase loud = both; loud.echoGain = 0.8f; // the film as loud as the voice
    const auto over = echoRun(loud);
    EchoCase loudOff = loud; loudOff.cancel = false;
    std::printf("    film as loud as the voice: %.2f dB (%.2f dB without)\n", over.voiceDistortion, echoRun(loudOff).voiceDistortion);

    EchoCase phones{60}; phones.voice = 0.25f; phones.echoGain = 0.0f;
    const auto h = echoRun(phones);
    std::printf("  headphones: voice differs by %.2f dB, echo assumed: %s\n", h.voiceDistortion, h.heard ? "yes" : "no");
    CHECK(!h.heard);
    CHECK(h.voiceDistortion < 0.5);
}

static void testLegacyPcm() {
    // 1.x sends 10 ms blocks of plain samples, without numbers or end marks.
    const Samples s = speech(20, 31);
    JitterBuffer jb(JitterBuffer::Codec::Pcm);
    Samples out;
    float o[F];
    size_t at = 0;
    double worst = 0.0;
    for (double now = 0; now < 20500; now += 20) {
        const bool stall = now > 8000 && now < 8600;
        while (!stall && at + 480 <= s.size() && static_cast<double>(at) / 48.0 <= now) {
            const auto b = pcm(s, at, 480);
            jb.pushPcm(reinterpret_cast<const uint8_t*>(b.data()), 960, now);
            at += 480;
        }
        jb.pull(o, now);
        out.insert(out.end(), o, o + F);
        if (now > 10500) worst = std::max(worst, jb.delay());
    }
    std::printf("  1.x voice: %.2f dB from the original, delay after a 0.6 s stall at most %.0f ms\n", distortion(s, out), worst);
    CHECK(distortion(s, out) < 2.0);
    CHECK(worst < 150);
    // Odd sizes and floods.
    std::vector<uint8_t> junk(5 * 1024 * 1024 + 1, 7);
    jb.pushPcm(junk.data(), junk.size(), 30000);
    jb.pushPcm(junk.data(), 1, 30001);
    CHECK(jb.bufferedMs() < 2100);
}

static void testJunk() {
    std::mt19937 rng(41);
    MicChain chain;
    auto good = sendAll(speech(5, 40), chain);
    JitterBuffer jb;
    float out[F];
    double now = 0;
    bool finite = true; float top = 0.0f; double most = 0.0;
    for (int i = 0; i < 60000; ++i) {
        std::vector<uint8_t> p(1 + rng() % 1400);
        for (auto& b : p) b = static_cast<uint8_t>(rng());
        auto seq = static_cast<uint16_t>(rng() % 8 ? i : rng());
        if (rng() % 3 == 0) { // damaged real packets get further into the decoder
            p = good[rng() % good.size()].data;
            for (int k = 0; k < 3; ++k) p[rng() % p.size()] ^= static_cast<uint8_t>(1u << (rng() % 8));
        }
        jb.push(seq, p.data(), p.size(), now);
        if (i % 2) {
            now += 20;
            jb.pull(out, now);
            for (const float x : out) { finite = finite && std::isfinite(x); top = std::max(top, std::abs(x)); }
        }
        most = std::max(most, jb.bufferedMs());
    }
    std::printf("  60000 junk packets: loudest sample %.1f, most held %.0f ms\n", top, most);
    CHECK(finite && most < 2200);
    // The other side restarted its counter: it must be heard at once.
    int heard = 0;
    for (int i = 0; i < 100; ++i) {
        jb.push(static_cast<uint16_t>(3 + i), good[static_cast<size_t>(i)].data.data(), good[static_cast<size_t>(i)].data.size(), now);
        now += 20;
        heard += jb.pull(out, now);
    }
    CHECK(heard > 60);
}

// ---------- the engine on pretend devices ----------
static bool until(const std::function<bool()>& f, std::chrono::milliseconds max = 4000ms) {
    const auto end = std::chrono::steady_clock::now() + max;
    while (std::chrono::steady_clock::now() < end) { if (f()) return true; std::this_thread::sleep_for(5ms); }
    return f();
}

static void testEngine() {
    auto a = std::make_shared<FakeIo::State>(), b = std::make_shared<FakeIo::State>();
    a->micSound = speech(60, 51, 0.25f, false);
    VoiceEngine sara(std::make_unique<FakeIo>(a)), nima(std::make_unique<FakeIo>(b));
    std::atomic<int> packets{0}, pcmBlocks{0};
    sara.setPacketCallback([&](std::vector<uint8_t> p, uint16_t seq) { ++packets; nima.pushPacket("sara", seq, p.data(), p.size()); });
    nima.setPacketCallback([](std::vector<uint8_t>, uint16_t) {});
    CHECK(sara.start({}) && nima.start({}));
    CHECK(until([&] { return b->played > 20; }));
    CHECK(sara.talking() && sara.micLevel() > 0.02f && !nima.talking());
    CHECK(until([&] { const auto s = nima.speakers(); return s.size() == 1 && s[0].id == "sara" && s[0].talking && s[0].level > 0.01f; }));

    sara.setMuted(true);
    std::this_thread::sleep_for(100ms);
    const int muted = packets;
    std::this_thread::sleep_for(200ms);
    CHECK(packets == muted);
    CHECK(until([&] { return sara.micLevel() > 0.02f; })); // the meter goes on, to show that the microphone works
    CHECK(until([&] { return !nima.speakers()[0].talking; }));
    sara.setMuted(false);
    CHECK(until([&] { return packets > muted + 5; }));

    // The chosen microphone is not there: the default one is used, and the chosen one as soon as it is back.
    VoiceEngine::Options o;
    o.microphone = "gone";
    sara.setOptions(o);
    std::this_thread::sleep_for(100ms);
    CHECK(!sara.micMissing() && until([&] { std::lock_guard l(a->mutex); return a->openMic == "m1"; }));
    { std::lock_guard l(a->mutex); a->mics.push_back({"gone", "Back again"}); }
    CHECK(until([&] { std::lock_guard l(a->mutex); return a->openMic == "gone"; }));
    // Unplugged in the middle of a word.
    { std::lock_guard l(a->mutex); a->mics.pop_back(); a->dead["gone"] = true; }
    CHECK(until([&] { std::lock_guard l(a->mutex); return a->openMic == "m1"; }));
    int before = packets;
    CHECK(until([&] { return packets > before + 5; }));
    // Windows switches to the headset.
    o.microphone.clear();
    sara.setOptions(o);
    { std::lock_guard l(a->mutex); a->defaultMic = "m2"; a->speakers.push_back({"s2", "Headset"}); a->defaultSpeaker = "s2"; }
    CHECK(until([&] { std::lock_guard l(a->mutex); return a->openMic == "m2" && a->openSpeaker == "s2"; }));
    // No microphone left: still listening, with a sentence, and it comes back by itself.
    { std::lock_guard l(a->mutex); a->mics.clear(); a->defaultMic.clear(); a->dead["m2"] = true; }
    CHECK(until([&] { return sara.micMissing(); }));
    std::printf("  \"%s\"\n", sara.error().c_str());
    CHECK(sara.running() && !sara.error().empty() && !sara.talking());
    { std::lock_guard l(a->mutex); a->mics = {{"m1", "Built-in"}}; a->defaultMic = "m1"; }
    CHECK(until([&] { return !sara.micMissing(); }));
    before = packets;
    CHECK(until([&] { return packets > before + 5; }));

    // A 1.x friend.
    sara.setPacketCallback(nullptr);
    nima.removeSpeaker("sara");
    sara.setPcmCallback([&](std::vector<uint8_t> p) { if (p.size() == 1920) ++pcmBlocks; nima.pushPcm("old", p); });
    const auto heard = [&](const char* id) { // a packet on its way may bring a removed friend back, silent
        for (const auto& s : nima.speakers()) if (s.id == id && s.talking) return true;
        return false;
    };
    CHECK(until([&] { return pcmBlocks > 10 && heard("old") && !heard("sara"); }));
    // The settings page: a meter only.
    const int opened = a->open;
    sara.setListenOnly(true);
    std::this_thread::sleep_for(80ms);
    before = pcmBlocks;
    CHECK(until([&] { return a->open == 1; }) && opened == 3);
    std::this_thread::sleep_for(150ms);
    CHECK(pcmBlocks == before && sara.micLevel() > 0.0f);
    std::printf("  engine: %.1f ms of work per second, echo measured against %s\n", nima.diagnostics().workMsPerSecond,
                nima.diagnostics().filmInReference ? "everything the PC plays" : "the voices");
    CHECK(nima.diagnostics().filmInReference);
    sara.stop(); nima.stop();
    CHECK(a->open == 0 && b->open == 0);

    // Refused by Windows.
    a->micFault = VoiceIo::Fault::Denied;
    CHECK(sara.start({}) == false); // the meter alone cannot work without a microphone
    sara.setListenOnly(false);
    CHECK(sara.start({}) && sara.micMissing());
    std::printf("  \"%s\"\n", sara.error().c_str());
    sara.stop();
    { std::lock_guard l(a->mutex); a->speakers.clear(); a->defaultSpeaker.clear(); a->mics.clear(); a->defaultMic.clear(); a->micFault = VoiceIo::Fault::None; }
    CHECK(!sara.start({}) && !sara.running() && !sara.error().empty());
    std::printf("  \"%s\"\n", sara.error().c_str());
}

static void testStorm() {
    auto a = std::make_shared<FakeIo::State>();
    a->micSound = speech(30, 61, 0.25f, false);
    VoiceEngine e(std::make_unique<FakeIo>(a));
    std::atomic<int> packets{0};
    e.setPacketCallback([&](std::vector<uint8_t> p, uint16_t s) { ++packets; e.pushPacket("me", s, p.data(), p.size()); });
    std::atomic_bool quit{false};
    std::vector<std::thread> noise;
    noise.emplace_back([&] { uint16_t s = 0; const uint8_t mark[] = {0x48}; while (!quit) { e.pushPacket("x", s++, mark, 1); e.pushPcm("y", std::vector<uint8_t>(960)); std::this_thread::yield(); } });
    noise.emplace_back([&] { while (!quit) { (void)e.speakers(); (void)e.micLevel(); (void)e.error(); e.setMuted(rand() % 2); e.removeSpeaker("x"); std::this_thread::sleep_for(1ms); } });
    noise.emplace_back([&] { while (!quit) { VoiceEngine::Options o; o.volume = 0.5; o.microphone = rand() % 2 ? "m2" : ""; o.echoCancellation = rand() % 2; e.setOptions(o); e.setListenOnly(rand() % 4 == 0); std::this_thread::sleep_for(3ms); } });
    noise.emplace_back([&] { while (!quit) { e.start({}); e.stop(); std::this_thread::sleep_for(15ms); } });
    for (int i = 0; i < 40; ++i) { e.start({}); if (i % 3) std::this_thread::sleep_for(20ms); e.stop(); std::this_thread::sleep_for(2ms); }
    quit = true;
    for (auto& t : noise) t.join();
    e.stop();
    std::printf("  %d devices opened, %d still open\n", a->opened.load(), a->open.load());
    CHECK(a->open == 0 && a->opened > 100);
    e.setListenOnly(false); e.setMuted(false);
    CHECK(e.start({}));
    const int before = packets;
    CHECK(until([&] { return packets > before + 5; }));
}

static void testNullDevice() {
    // SYNCPLAY_TEST=1 (set in main): the real entry point must pick the silent device.
    const auto mics = VoiceEngine::microphones();
    CHECK(mics.size() == 1 && mics[0].id == "null");
    VoiceEngine e;
    int packets = 0;
    e.setPacketCallback([&](std::vector<uint8_t>, uint16_t) { ++packets; });
    CHECK(e.start({}));
    std::this_thread::sleep_for(600ms);
    CHECK(e.running() && !e.micMissing() && e.error().empty());
    e.stop();
    CHECK(packets == 0);
}

static void testCost() {
    const Samples s = speech(30, 71), f = film(30, 72);
    const auto ms = [](auto fn) { const auto t = std::chrono::steady_clock::now(); fn(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
    MicChain c;
    EchoReference ref;
    std::vector<Packet> sent;
    uint16_t seq = 0;
    const double up = ms([&] {
        for (size_t i = 0; (i + 1) * F <= s.size(); ++i) {
            const auto m = pcm(s, i * F), r = pcm(f, i * F);
            int16_t aligned[F];
            ref.push(r.data(), F);
            const SampleRing::Stamp stamp{(i + 1) * F, static_cast<int64_t>(i + 1) * 20'000'000};
            ref.pull(m.data(), stamp, stamp, aligned);
            c.process(m.data(), aligned, ref.takeJump(), true, false);
            for (const auto& o : c.out()) c.encode(o, [&](std::vector<uint8_t> p) { sent.push_back({static_cast<double>(i) * 20, seq++, std::move(p)}); });
        }
    });
    const double down = ms([&] { receiveAll(sent, 30000); });
    std::printf("  microphone side %.2f %%, each friend who talks %.2f %% of one processor core\n", up / 300.0, down / 300.0);
    CHECK(up / 300.0 < 10.0 && down / 300.0 < 3.0);
}

int main(int argc, char** argv) {
#ifdef _WIN32
    _putenv_s("SYNCPLAY_TEST", "1");
#else
    setenv("SYNCPLAY_TEST", "1", 1);
#endif
    std::string only;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if ((arg == "--wav" || arg == "--film") && i + 1 < argc) {
            std::ifstream in(argv[++i], std::ios::binary);
            std::vector<char> raw((std::istreambuf_iterator<char>(in)), {});
            for (size_t k = 44; k + 1 < raw.size(); k += 2) {
                int16_t v; std::memcpy(&v, &raw[k], 2);
                (arg == "--wav" ? g_wav : g_filmWav).push_back(static_cast<float>(v) / 32768.0f);
            }
        } else {
            only = arg;
        }
    }
    const std::pair<const char*, void (*)()> tests[] = {
        {"loss", testLoss}, {"hiccup", testHiccup}, {"drift", testDrift}, {"mixer", testMixer}, {"silence", testSilence},
        {"gain", testGain}, {"echo", testEcho}, {"legacy", testLegacyPcm}, {"junk", testJunk}, {"engine", testEngine},
        {"storm", testStorm}, {"null device", testNullDevice}, {"cost", testCost}};
    for (const auto& [name, fn] : tests) {
        if (!only.empty() && std::string(name).find(only) == std::string::npos) continue;
        const auto t = std::chrono::steady_clock::now();
        std::printf("== %s\n", name);
        fn();
        std::printf("  (%.1f s)\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count());
        std::fflush(stdout);
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
