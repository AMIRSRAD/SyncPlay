#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "voice_engine.h"

// The sound devices, behind an interface so tests can use pretend ones.
// Everything is 48 kHz mono s16; the system converts.
class VoiceIo {
public:
    enum class Kind { Speaker, Microphone, Loopback }; // Loopback = what the speaker plays, film included
    enum class Fault { None, Missing, Denied, Busy, Failed };

    // Runs on the device's own thread: it must not allocate, wait or log.
    // Speaker: fill `out`. Others: read `in`.
    using Callback = std::function<void(int16_t* out, const int16_t* in, size_t frames)>;

    struct Stream {
        virtual ~Stream() = default;       // stops the device and waits for its callback
        virtual bool alive() const = 0;    // false once unplugged or failed
    };

    virtual ~VoiceIo() = default;
    // id "" = the system's default device. Loopback takes the id of a speaker.
    virtual std::unique_ptr<Stream> open(Kind kind, const std::string& id, Callback callback, Fault& fault) = 0;
    virtual std::string defaultId(Kind kind) = 0; // "" when there is none
    virtual std::vector<VoiceEngine::Device> list(Kind kind) = 0;

    // The PC's devices. With SYNCPLAY_TEST=1 a silent pretend device, never real ones.
    // Create, use and destroy it on one thread (Windows sets up its sound system per thread).
    static std::unique_ptr<VoiceIo> system();
};
