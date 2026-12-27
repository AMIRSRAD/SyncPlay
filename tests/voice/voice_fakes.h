// Shared by voice_tests and voice_qt_tests: a made-up voice and pretend sound devices.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "src/voice/voice_io.h"

using namespace std::chrono_literals;
using Samples = std::vector<float>;
constexpr int F = 960;
constexpr double kPi = std::numbers::pi;

inline Samples g_wav; // real speech instead, with --wav

// Something with the features of speech: a voice pitch, moving formants, syllables, hisses and
// pauses between sentences.
inline Samples speech(double seconds, unsigned seed, float loudness = 0.25f, bool pauses = true) {
    if (!g_wav.empty()) {
        Samples s(static_cast<size_t>(seconds * 48000));
        for (size_t i = 0; i < s.size(); ++i)
            s[i] = g_wav[(i + seed * 48000ull * 3) % g_wav.size()] * loudness / 0.25f;
        return s;
    }
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::normal_distribution<double> noise(0.0, 1.0);
    Samples out(static_cast<size_t>(seconds * 48000), 0.0f);
    const double base = 95.0 + 120.0 * u(rng);
    double phase = 0.0;
    double z[4][2] = {};
    size_t at = static_cast<size_t>(0.2 * 48000);
    while (at < out.size()) {
        const int syllables = 5 + static_cast<int>(u(rng) * 8);
        double lastF[3] = {500, 1500, 2500};
        for (int s = 0; s < syllables && at < out.size(); ++s) {
            const size_t len = static_cast<size_t>((0.12 + 0.14 * u(rng)) * 48000);
            const double f[3] = {300 + 550 * u(rng), 900 + 1300 * u(rng), 2300 + 900 * u(rng)};
            const double pitch = base * (1.15 - 0.3 * s / syllables) * (0.95 + 0.1 * u(rng));
            const bool hiss = u(rng) < 0.35;
            const double strength = 0.5 + 0.5 * u(rng);
            for (size_t i = 0; i < len && at + i < out.size(); ++i) {
                const double t = static_cast<double>(i) / static_cast<double>(len);
                const double p = pitch * (1.0 + 0.01 * std::sin(2 * kPi * 5.5 * static_cast<double>(at + i) / 48000));
                phase += p / 48000.0;
                double x = 0.0;
                if (phase >= 1.0) { phase -= 1.0; x = 60.0; }
                x += noise(rng) * 0.25;
                if (hiss && t < 0.3) x = noise(rng) * 5.0;
                const double env = std::pow(std::sin(kPi * std::min(1.0, t * 1.02)), 0.6) * strength;
                double y = 0.0;
                for (int k = 0; k < 3; ++k) {
                    const double fk = lastF[k] + (f[k] - lastF[k]) * std::min(1.0, t * 4), bw = 70.0 + 40.0 * k;
                    const double r = std::exp(-kPi * bw / 48000.0);
                    const double v = x * (1 - r) + 2 * r * std::cos(2 * kPi * fk / 48000.0) * z[k][0] - r * r * z[k][1];
                    z[k][1] = z[k][0]; z[k][0] = v;
                    y += v * (k == 0 ? 1.0 : k == 1 ? 0.6 : 0.35);
                }
                if (hiss && t < 0.3) y = y * 0.3 + noise(rng) * 0.6;
                out[at + i] = static_cast<float>(y * env);
            }
            std::copy(f, f + 3, lastF);
            at += len;
            if (u(rng) < 0.25) at += static_cast<size_t>(0.05 * 48000);
        }
        if (pauses) at += static_cast<size_t>((0.7 + 1.0 * u(rng)) * 48000);
    }
    float peak = 1e-6f;
    for (const float x : out) peak = std::max(peak, std::abs(x));
    for (float& x : out) x *= loudness * 2.0f / peak;
    if (pauses) // ends in silence, like every real sentence
        std::fill(out.end() - std::min<ptrdiff_t>(48000, static_cast<ptrdiff_t>(out.size())), out.end(), 0.0f);
    return out;
}

inline std::vector<int16_t> pcm(const Samples& s, size_t at, size_t n = F) {
    std::vector<int16_t> out(n, 0);
    for (size_t i = 0; i < n && at + i < s.size(); ++i)
        out[i] = static_cast<int16_t>(std::clamp(s[at + i], -1.0f, 1.0f) * 32767.0f);
    return out;
}

struct FakeIo : VoiceIo {
    struct State {
        std::mutex mutex;
        std::vector<VoiceEngine::Device> mics{{"m1", "Built-in"}, {"m2", "Headset"}}, speakers{{"s1", "Speakers"}};
        std::string defaultMic = "m1", defaultSpeaker = "s1", openMic, openSpeaker;
        Fault micFault = Fault::None;
        std::map<std::string, bool> dead;
        std::atomic<int> open{0}, opened{0};
        Samples micSound; std::atomic<size_t> micAt{0};
        std::atomic<int> played{0};
    };
    struct Fake : Stream {
        State& s; std::string id; std::atomic_bool quit{false}; std::thread t;
        Fake(State& st, Kind kind, std::string i, Callback cb) : s(st), id(std::move(i)) {
            ++s.open; ++s.opened;
            t = std::thread([this, kind, cb = std::move(cb)] {
                auto next = std::chrono::steady_clock::now();
                std::vector<int16_t> block(480);
                while (!quit) {
                    if (alive()) {
                        if (kind == Kind::Speaker) {
                            cb(block.data(), nullptr, 480);
                            for (const int16_t x : block) if (std::abs(int{x}) > 300) { ++s.played; break; }
                        } else if (kind == Kind::Microphone) {
                            const auto p = pcm(s.micSound, s.micAt.fetch_add(480), 480);
                            cb(nullptr, p.data(), 480);
                        } else {
                            std::fill(block.begin(), block.end(), int16_t{0});
                            cb(nullptr, block.data(), 480);
                        }
                    }
                    next += 10ms;
                    std::this_thread::sleep_until(next);
                }
            });
        }
        ~Fake() override { quit = true; t.join(); --s.open; }
        bool alive() const override { std::lock_guard l(s.mutex); const auto i = s.dead.find(id); return i == s.dead.end() || !i->second; }
    };
    std::shared_ptr<State> s;
    explicit FakeIo(std::shared_ptr<State> st) : s(std::move(st)) {}
    std::unique_ptr<Stream> open(Kind kind, const std::string& id, Callback cb, Fault& fault) override {
        {
            std::lock_guard l(s->mutex);
            const auto& all = kind == Kind::Microphone ? s->mics : s->speakers;
            fault = std::any_of(all.begin(), all.end(), [&](auto& d) { return d.id == id; }) ? Fault::None : Fault::Missing;
            if (kind == Kind::Microphone && s->micFault != Fault::None) fault = s->micFault;
            if (fault != Fault::None) return nullptr;
            if (kind == Kind::Microphone) s->openMic = id;
            if (kind == Kind::Speaker) s->openSpeaker = id;
        }
        return std::make_unique<Fake>(*s, kind, id, std::move(cb));
    }
    std::string defaultId(Kind kind) override { std::lock_guard l(s->mutex); return kind == Kind::Microphone ? s->defaultMic : s->defaultSpeaker; }
    std::vector<VoiceEngine::Device> list(Kind kind) override { std::lock_guard l(s->mutex); return kind == Kind::Microphone ? s->mics : s->speakers; }
};
