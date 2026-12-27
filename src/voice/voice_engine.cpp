#include "voice_engine.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <random>
#include <semaphore>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

#include "../../core/logging.h"
#include "echo_reference.h"
#include "jitter_buffer.h"
#include "mic_chain.h"
#include "sample_ring.h"
#include "voice_io.h"
#include "voice_mixer.h"

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Fault = VoiceIo::Fault;
using Kind = VoiceIo::Kind;

namespace {
constexpr size_t kFrame = 960;
constexpr size_t kMaxSpeakers = 32;

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

const char* describe(Fault f) {
    switch (f) {
        case Fault::None: return "ok";
        case Fault::Missing: return "missing";
        case Fault::Denied: return "denied";
        case Fault::Busy: return "busy";
        default: return "failed";
    }
}
}

// Threads: each sound device has its own callback thread, which only moves samples to or from a
// ring. The worker does all the sound work. The keeper opens devices and replaces them
// when they disappear or Windows switches to another one.
struct VoiceEngine::Impl {
    std::unique_ptr<VoiceIo> given; // tests

    std::mutex lifecycle;           // start/stop, one at a time
    std::thread worker, keeper;
    std::atomic_bool running{false}, quit{false};
    std::counting_semaphore<> wake{0};

    mutable std::mutex mutex;       // everything up to the blank line
    std::condition_variable keeperWake, keeperDone;
    Options options;
    int optionsVersion = 0;
    bool poke = false, firstRoundDone = false;
    Fault micFault = Fault::None, speakerFault = Fault::None;
    std::shared_ptr<const std::function<void(std::vector<uint8_t>, uint16_t)>> onPacket;
    std::shared_ptr<const std::function<void(std::vector<uint8_t>)>> onPcm;
    Diagnostics diag;

    std::atomic_bool muted{false}, listenOnly{false}, isTalking{false}, micOpen{false};
    std::atomic<float> level{0.0f};
    uint16_t seq = static_cast<uint16_t>(std::random_device{}()); // goes on over calls, see JitterBuffer

    // Device callbacks <-> worker.
    SampleRing micRing, refRing, tapRing, outRing;
    std::atomic<int64_t> lastCall[3] = {};
    std::atomic<size_t> largestAsk{480};

    // Friends. The lock is held for the time it takes to decode 20 ms.
    struct Voice {
        std::unique_ptr<JitterBuffer> buffer;
        bool pcm = false;
        float level = 0.0f;
        int64_t loudAt = 0;
    };
    mutable std::mutex voicesMutex;
    std::map<std::string, Voice> voices;

    // Worker only.
    MicChain chain;
    EchoReference echo;
    VoiceMixer mixer;
    int source = 0; // 0 none, 1 loopback, 2 our own voices
    uint64_t micRead = 0;

    // ---- devices (keeper thread) ----
    struct Slot {
        std::unique_ptr<VoiceIo::Stream> stream;
        std::string id;
        int64_t openedAt = 0, retryAt = 0;
        Fault fault = Fault::None;
    };

    VoiceIo::Callback callbackFor(Kind kind) {
        switch (kind) {
            case Kind::Speaker:
                return [this](int16_t* out, const int16_t*, size_t n) {
                    const size_t got = outRing.read(out, n);
                    std::fill(out + got, out + n, int16_t{0});
                    const int64_t now = nowNs();
                    tapRing.write(out, n, now);
                    lastCall[0].store(now, std::memory_order_relaxed);
                    if (n > largestAsk.load(std::memory_order_relaxed))
                        largestAsk.store(std::min<size_t>(n, 4800), std::memory_order_relaxed);
                    wake.release();
                };
            case Kind::Microphone:
                return [this](int16_t*, const int16_t* in, size_t n) {
                    const int64_t now = nowNs();
                    micRing.write(in, n, now);
                    lastCall[1].store(now, std::memory_order_relaxed);
                    wake.release();
                };
            default:
                return [this](int16_t*, const int16_t* in, size_t n) {
                    const int64_t now = nowNs();
                    refRing.write(in, n, now);
                    lastCall[2].store(now, std::memory_order_relaxed);
                };
        }
    }

    void close(Slot& slot) {
        slot.stream.reset();
        slot.id.clear();
    }

    // Makes `slot` play or record on the device the user asked for, or the system's default
    // when that one is not there.
    void keep(VoiceIo& io, Slot& slot, Kind kind, bool want, const std::string& wanted) {
        const int64_t now = nowNs();
        if (!want) {
            close(slot);
            slot.fault = Fault::None;
            slot.retryAt = 0;
            return;
        }
        if (slot.stream) {
            const int64_t heard = std::max(slot.openedAt, lastCall[static_cast<int>(kind)].load(std::memory_order_relaxed));
            // Some drivers go quiet instead of reporting that the device was unplugged.
            const bool stuck = kind != Kind::Loopback && now - heard > 2'000'000'000;
            if (!slot.stream->alive() || stuck) {
                LogWarn("voice") << "Sound device " << static_cast<int>(kind) << " stopped" << std::endl;
                close(slot);
                slot.retryAt = 0;
            }
        }

        std::string id = wanted;
        if (!id.empty() && kind != Kind::Loopback) {
            const auto all = io.list(kind);
            if (std::none_of(all.begin(), all.end(), [&](const Device& d) { return d.id == id; }))
                id.clear();
        }
        if (id.empty())
            id = io.defaultId(kind);
        if (slot.stream && slot.id == id)
            return;
        if (slot.id != id)
            slot.retryAt = 0; // another device, another chance
        close(slot);
        if (id.empty()) {
            setFault(slot, kind, Fault::Missing);
            return;
        }
        if (now < slot.retryAt) {
            slot.id = id;
            return;
        }
        Fault fault = Fault::None;
        slot.stream = io.open(kind, id, callbackFor(kind), fault);
        slot.id = id;
        slot.openedAt = nowNs();
        slot.retryAt = slot.openedAt + (kind == Kind::Loopback ? 30'000'000'000 : 2'000'000'000);
        if (slot.stream) {
            std::lock_guard lock(mutex);
            ++diag.deviceStarts;
        }
        setFault(slot, kind, slot.stream ? Fault::None : fault);
    }

    void setFault(Slot& slot, Kind kind, Fault fault) {
        if (slot.fault != fault || slot.stream)
            LogInfo("voice") << "Sound device " << static_cast<int>(kind) << ": " << describe(fault) << std::endl;
        slot.fault = fault;
    }

    void keepDevices() {
        std::unique_ptr<VoiceIo> own;
        if (!given)
            own = VoiceIo::system();
        VoiceIo& io = given ? *given : *own;
        Slot speaker, mic, loopback;
        while (!quit) {
            Options o;
            {
                std::lock_guard lock(mutex);
                o = options;
                poke = false;
            }
            const bool call = !listenOnly;
            keep(io, speaker, Kind::Speaker, call, o.output);
            keep(io, mic, Kind::Microphone, true, o.microphone);
            micOpen = mic.stream != nullptr;
            // What the speaker plays, the film included, taken from the same device that plays
            // our voices. They keep it running, so it never falls silent on its own.
            keep(io, loopback, Kind::Loopback, call && o.echoCancellation && speaker.stream && mic.stream, speaker.id);

            std::unique_lock lock(mutex);
            micFault = mic.fault;
            speakerFault = speaker.fault;
            firstRoundDone = true;
            keeperDone.notify_all();
            keeperWake.wait_for(lock, 1s, [&] { return poke || quit.load(); });
        }
        micOpen = false;
        close(loopback);
        close(mic);
        close(speaker);
    }

    // ---- sound (worker thread) ----
    void work() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
        int seen = -1;
        float volume = 0.0f;
        bool wantEcho = true;
        double busy = 0.0;
        int64_t secondStart = nowNs();
        while (!quit) {
            (void)wake.try_acquire_for(20ms);
            while (wake.try_acquire()) {}
            const int64_t begin = nowNs();
            {
                std::lock_guard lock(mutex);
                if (seen != optionsVersion) {
                    seen = optionsVersion;
                    volume = static_cast<float>(std::clamp(options.volume, 0.0, 1.0));
                    wantEcho = options.echoCancellation;
                    chain.setOptions({std::clamp(options.threshold, 0.0, 1.0), options.noiseSuppression, wantEcho,
                                      options.automaticGain});
                }
            }
            fillSpeaker(volume);
            hearMicrophone(wantEcho);
            const int64_t end = nowNs();
            busy += static_cast<double>(end - begin) / 1e6;
            if (end - secondStart >= 1'000'000'000) {
                const double seconds = static_cast<double>(end - secondStart) / 1e9;
                double worst = 0.0;
                {
                    std::lock_guard lock(voicesMutex);
                    for (const auto& [id, v] : voices)
                        worst = std::max(worst, v.buffer->bufferedMs());
                }
                std::lock_guard lock(mutex);
                diag.workMsPerSecond = busy / seconds;
                diag.echoDelayMs = echo.delayMs();
                diag.clockDriftPpm = echo.driftPpm();
                diag.echoHeard = source != 0 && echo.echoHeard();
                diag.filmInReference = source == 1;
                diag.worstDelayMs = worst;
                busy = 0.0;
                secondStart = end;
            }
        }
    }

    void fillSpeaker(float volume) {
        // Enough for two requests of the device, at least one frame of ours.
        const size_t want = std::max(kFrame, 2 * largestAsk.load(std::memory_order_relaxed));
        while (outRing.size() < want) {
            const int64_t now = nowNs();
            float voice[kFrame];
            int16_t out[kFrame];
            mixer.begin();
            {
                std::lock_guard lock(voicesMutex);
                for (auto& [id, v] : voices) {
                    float peak = 0.0f;
                    if (v.buffer->pull(voice, static_cast<double>(now) / 1e6)) {
                        mixer.add(voice);
                        for (const float x : voice)
                            peak = std::max(peak, std::abs(x));
                    }
                    v.level = std::max(peak, v.level * 0.75f);
                    if (peak > 0.01f)
                        v.loudAt = now;
                }
            }
            mixer.finish(volume, out);
            outRing.write(out, kFrame, now);
        }
    }

    void drain(SampleRing& ring, bool use) {
        int16_t block[kFrame];
        while (const size_t n = ring.read(block, kFrame))
            if (use)
                echo.push(block, n);
    }

    void hearMicrophone(bool wantEcho) {
        // Behind by a quarter second (the PC was busy): what lies there is of no use to anyone.
        int16_t mic[kFrame], reference[kFrame];
        while (micRing.size() > 12 * kFrame)
            micRead += micRing.read(mic, kFrame);

        const bool meterOnly = listenOnly;
        const int64_t now = nowNs();
        const auto fresh = [&](const SampleRing& r) { const auto s = r.stamp(); return s.count > 0 && now - s.ns < 400'000'000; };
        int next = 0;
        if (wantEcho && !meterOnly)
            next = fresh(refRing) ? 1 : fresh(tapRing) ? 2 : 0;
        bool switched = false;
        if (next != source) {
            source = next;
            echo.reset();
            switched = true;
        }
        if (source != 1)
            drain(refRing, false);
        if (source != 2)
            drain(tapRing, false);

        while (micRing.size() >= kFrame && !quit) {
            micRing.read(mic, kFrame);
            micRead += kFrame;
            bool haveReference = false;
            if (source != 0) {
                SampleRing& ring = source == 1 ? refRing : tapRing;
                const auto refStamp = ring.stamp();
                drain(ring, true);
                auto stamp = micRing.stamp();
                stamp.ns -= static_cast<int64_t>(static_cast<double>(stamp.count - micRead) * 1e9 / 48000.0);
                stamp.count = micRead;
                haveReference = echo.pull(mic, stamp, refStamp, reference);
            }
            const bool jumped = echo.takeJump() || switched;
            switched = false;
            chain.process(mic, haveReference ? reference : nullptr, jumped, echo.echoHeard(), muted || meterOnly);
            level.store(chain.level(), std::memory_order_relaxed);
            isTalking.store(chain.open(), std::memory_order_relaxed);
            send();
        }
        if (!micOpen) {
            level = 0.0f;
            isTalking = false;
        }
    }

    void send() {
        if (chain.out().empty() || listenOnly)
            return;
        std::shared_ptr<const std::function<void(std::vector<uint8_t>, uint16_t)>> packetTo;
        std::shared_ptr<const std::function<void(std::vector<uint8_t>)>> pcmTo;
        {
            std::lock_guard lock(mutex);
            packetTo = onPacket;
            pcmTo = onPcm;
        }
        for (const auto& frame : chain.out()) {
            if (packetTo)
                chain.encode(frame, [&](std::vector<uint8_t> packet) { (*packetTo)(std::move(packet), seq++); });
            if (pcmTo) {
                std::vector<uint8_t> bytes(kFrame * 2);
                for (size_t i = 0; i < kFrame; ++i) {
                    const auto v = static_cast<uint16_t>(frame.pcm[i]);
                    bytes[i * 2] = static_cast<uint8_t>(v & 0xff);
                    bytes[i * 2 + 1] = static_cast<uint8_t>(v >> 8);
                }
                (*pcmTo)(std::move(bytes));
            }
        }
    }

    void stopThreads() {
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        keeperWake.notify_all();
        if (keeper.joinable())
            keeper.join();
        wake.release();
        if (worker.joinable())
            worker.join();
        running = false;
        level = 0.0f;
        isTalking = false;
        for (auto* ring : {&micRing, &refRing, &tapRing, &outRing})
            ring->clear();
        micRead = 0;
        source = 0;
        std::lock_guard lock(voicesMutex);
        voices.clear();
    }

    Voice* voiceOf(const std::string& id, bool pcm) {
        auto it = voices.find(id);
        if (it == voices.end()) {
            if (voices.size() >= kMaxSpeakers)
                return nullptr;
            it = voices.emplace(id, Voice{}).first;
        }
        if (!it->second.buffer || it->second.pcm != pcm) {
            it->second.buffer = std::make_unique<JitterBuffer>(pcm ? JitterBuffer::Codec::Pcm : JitterBuffer::Codec::Opus);
            it->second.pcm = pcm;
        }
        return &it->second;
    }
};

VoiceEngine::VoiceEngine() : m(new Impl) {}
VoiceEngine::VoiceEngine(std::unique_ptr<VoiceIo> io) : m(new Impl) { m->given = std::move(io); }
VoiceEngine::~VoiceEngine() { stop(); }

bool VoiceEngine::start(const Options& options) {
    std::lock_guard one(m->lifecycle);
    if (m->running) {
        setOptions(options);
        return true;
    }
    {
        std::lock_guard lock(m->mutex);
        m->options = options;
        ++m->optionsVersion;
        m->quit = false;
        m->firstRoundDone = m->poke = false;
        m->micFault = m->speakerFault = Fault::None;
        m->diag = {};
    }
    m->running = true;
    m->worker = std::thread([this] { m->work(); });
    m->keeper = std::thread([this] { m->keepDevices(); });
    bool ok;
    {
        std::unique_lock lock(m->mutex);
        m->keeperDone.wait(lock, [&] { return m->firstRoundDone; });
        ok = m->micFault == Fault::None || (m->speakerFault == Fault::None && !m->listenOnly);
    }
    if (!ok)
        m->stopThreads(); // the faults stay, for error()
    return ok;
}

void VoiceEngine::stop() {
    std::lock_guard one(m->lifecycle);
    if (m->running)
        m->stopThreads();
    std::lock_guard lock(m->mutex);
    m->micFault = m->speakerFault = Fault::None;
}

bool VoiceEngine::running() const { return m->running; }

void VoiceEngine::setOptions(const Options& options) {
    {
        std::lock_guard lock(m->mutex);
        const Options& o = m->options;
        // Only device choices need the keeper at once; a volume slider does not.
        m->poke = m->poke || o.microphone != options.microphone || o.output != options.output ||
                  o.echoCancellation != options.echoCancellation;
        m->options = options;
        ++m->optionsVersion;
    }
    m->keeperWake.notify_all();
}

void VoiceEngine::setMuted(bool muted) { m->muted = muted; }

void VoiceEngine::setListenOnly(bool on) {
    if (m->listenOnly.exchange(on) == on)
        return;
    {
        std::lock_guard lock(m->mutex);
        m->poke = true;
    }
    m->keeperWake.notify_all();
}

bool VoiceEngine::micMissing() const {
    std::lock_guard lock(m->mutex);
    return m->micFault != Fault::None;
}

bool VoiceEngine::speakerMissing() const {
    std::lock_guard lock(m->mutex);
    return m->speakerFault != Fault::None;
}

std::string VoiceEngine::error() const {
    std::lock_guard lock(m->mutex);
    const Fault mic = m->micFault, speaker = m->speakerFault;
    if (speaker != Fault::None && mic != Fault::None && mic != Fault::Denied)
        return "No working speaker or microphone was found. Connect one and try again.";
    if (mic == Fault::Denied)
        return "Windows does not allow apps to use the microphone. Turn on \"Let desktop apps access your "
               "microphone\" in Windows settings, under Privacy & security, Microphone.";
    if (mic == Fault::Missing)
        return "No microphone was found. You can hear your friends, but they cannot hear you until you connect one.";
    if (mic == Fault::Busy)
        return "Another app is using the microphone. Close it, or choose another microphone in the settings.";
    if (mic == Fault::Failed)
        return "The microphone did not start. Reconnect it, or choose another one in the settings.";
    if (speaker != Fault::None)
        return "No working speaker or headphones were found. Connect one to hear your friends.";
    return {};
}

void VoiceEngine::setPacketCallback(std::function<void(std::vector<uint8_t>, uint16_t)> cb) {
    std::lock_guard lock(m->mutex);
    m->onPacket = cb ? std::make_shared<const std::function<void(std::vector<uint8_t>, uint16_t)>>(std::move(cb)) : nullptr;
}

void VoiceEngine::setPcmCallback(std::function<void(std::vector<uint8_t>)> cb) {
    std::lock_guard lock(m->mutex);
    m->onPcm = cb ? std::make_shared<const std::function<void(std::vector<uint8_t>)>>(std::move(cb)) : nullptr;
}

void VoiceEngine::pushPacket(const std::string& speaker, uint16_t seq, const uint8_t* data, size_t size) {
    if (!m->running || m->listenOnly)
        return;
    const double now = static_cast<double>(nowNs()) / 1e6;
    std::lock_guard lock(m->voicesMutex);
    if (auto* v = m->voiceOf(speaker, false))
        v->buffer->push(seq, data, size, now);
}

void VoiceEngine::pushPcm(const std::string& speaker, const std::vector<uint8_t>& pcm) {
    if (!m->running || m->listenOnly)
        return;
    const double now = static_cast<double>(nowNs()) / 1e6;
    std::lock_guard lock(m->voicesMutex);
    if (auto* v = m->voiceOf(speaker, true))
        v->buffer->pushPcm(pcm.data(), pcm.size(), now);
}

void VoiceEngine::removeSpeaker(const std::string& speaker) {
    std::lock_guard lock(m->voicesMutex);
    m->voices.erase(speaker);
}

float VoiceEngine::micLevel() const { return m->level.load(std::memory_order_relaxed); }
// The worker notices a lost microphone a moment after the keeper: never both "missing" and "talking".
bool VoiceEngine::talking() const { return m->micOpen && m->isTalking.load(std::memory_order_relaxed); }

std::vector<VoiceEngine::Speaker> VoiceEngine::speakers() const {
    const int64_t now = nowNs();
    std::vector<Speaker> out;
    std::lock_guard lock(m->voicesMutex);
    for (const auto& [id, v] : m->voices)
        out.push_back({id, v.level, now - v.loudAt < 300'000'000});
    return out;
}

std::vector<VoiceEngine::Device> VoiceEngine::microphones() {
    return VoiceIo::system()->list(Kind::Microphone);
}

VoiceEngine::Diagnostics VoiceEngine::diagnostics() const {
    std::lock_guard lock(m->mutex);
    return m->diag;
}
