#include "voice_io.h"

// A private copy of miniaudio, so this file works whether or not another part of the
// program also contains one.
#define MA_API static
#define ma_atomic_global_lock voice_ma_atomic_global_lock // the one name MA_API does not cover
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_NULL
#if defined(_WIN32)
#define MA_ENABLE_WASAPI
#elif defined(__APPLE__)
#define MA_ENABLE_COREAUDIO
#elif defined(__ANDROID__)
#define MA_ENABLE_AAUDIO
#define MA_ENABLE_OPENSL
#else
#define MA_ENABLE_PULSEAUDIO
#define MA_ENABLE_ALSA
#endif
#define MINIAUDIO_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4505) // unused functions of the private copy
#endif
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <atomic>

#include "../../core/test_mode.h"

namespace {

// Device ids as text. WASAPI's are UTF-16 strings of plain ASCII.
std::string idText(const ma_device_id& id, ma_backend backend) {
    if (backend == ma_backend_wasapi) {
        std::string s;
        for (size_t i = 0; i < sizeof(id.wasapi) / sizeof(id.wasapi[0]) && id.wasapi[i]; ++i)
            s.push_back(id.wasapi[i] < 128 ? static_cast<char>(id.wasapi[i]) : '?');
        return s;
    }
    if (backend == ma_backend_null)
        return "null";
    static const char hex[] = "0123456789abcdef";
    std::string s;
    const auto* p = reinterpret_cast<const uint8_t*>(&id);
    size_t end = sizeof(id);
    while (end > 0 && p[end - 1] == 0)
        --end;
    for (size_t i = 0; i < end; ++i) {
        s.push_back(hex[p[i] >> 4]);
        s.push_back(hex[p[i] & 15]);
    }
    return s;
}

VoiceIo::Fault faultOf(ma_result r) {
    switch (r) {
        case MA_SUCCESS: return VoiceIo::Fault::None;
        case MA_ACCESS_DENIED: return VoiceIo::Fault::Denied;
        case MA_BUSY: case MA_SHARE_MODE_NOT_SUPPORTED: return VoiceIo::Fault::Busy;
        case MA_NO_DEVICE: case MA_DOES_NOT_EXIST: case MA_UNAVAILABLE: return VoiceIo::Fault::Missing;
        default: return VoiceIo::Fault::Failed;
    }
}

struct MaStream final : VoiceIo::Stream {
    ma_device device{};
    VoiceIo::Callback callback;
    std::atomic_bool running{false};
    std::atomic_bool closing{false};
    bool ready = false;

    ~MaStream() override {
        closing = true;
        if (ready)
            ma_device_uninit(&device);
    }
    bool alive() const override { return running.load(std::memory_order_relaxed); }

    static void onData(ma_device* d, void* out, const void* in, ma_uint32 frames) {
        auto* self = static_cast<MaStream*>(d->pUserData);
        self->callback(static_cast<int16_t*>(out), static_cast<const int16_t*>(in), frames);
    }
    static void onNotify(const ma_device_notification* n) {
        // Unplugged, disabled or the driver gave up. The engine opens a device again.
        if (n->type == ma_device_notification_type_stopped)
            static_cast<MaStream*>(n->pDevice->pUserData)->running = false;
    }
};

class MaIo final : public VoiceIo {
public:
    explicit MaIo(bool pretend) {
        const ma_backend backends[] = {ma_backend_null};
        m_ready = ma_context_init(pretend ? backends : nullptr, pretend ? 1 : 0, nullptr, &m_context) == MA_SUCCESS;
        // Without a working sound system miniaudio falls back to its null backend. A call
        // that seems fine but is deaf and mute is worse than an error.
        if (m_ready && !pretend && m_context.backend == ma_backend_null) {
            ma_context_uninit(&m_context);
            m_ready = false;
        }
    }
    ~MaIo() override {
        if (m_ready)
            ma_context_uninit(&m_context);
    }

    std::unique_ptr<Stream> open(Kind kind, const std::string& id, Callback callback, Fault& fault) override {
        fault = Fault::Missing;
        if (!m_ready)
            return nullptr;
        const ma_device_type listType = kind == Kind::Microphone ? ma_device_type_capture : ma_device_type_playback;
        ma_device_id wanted{};
        bool found = false;
        if (!id.empty()) {
            each(listType, [&](const ma_device_info& info) {
                if (!found && idText(info.id, m_context.backend) == id) {
                    wanted = info.id;
                    found = true;
                }
            });
            if (!found)
                return nullptr;
        }

        ma_device_config config = ma_device_config_init(kind == Kind::Speaker ? ma_device_type_playback
                : kind == Kind::Microphone ? ma_device_type_capture : ma_device_type_loopback);
        config.sampleRate = 48000;
        config.periodSizeInMilliseconds = 10;
        config.playback.format = config.capture.format = ma_format_s16;
        config.playback.channels = config.capture.channels = 1;
        if (kind == Kind::Speaker)
            config.playback.pDeviceID = found ? &wanted : nullptr;
        else
            config.capture.pDeviceID = found ? &wanted : nullptr;
        config.dataCallback = MaStream::onData;
        config.notificationCallback = MaStream::onNotify;
        // The engine follows the default device itself: miniaudio does it inside a Windows
        // notification, three times per change, and gives up for good if one attempt fails.
        config.wasapi.noAutoStreamRouting = MA_TRUE;

        auto stream = std::make_unique<MaStream>();
        stream->callback = std::move(callback);
        config.pUserData = stream.get();
        ma_result r = ma_device_init(&m_context, &config, &stream->device);
        if (r == MA_SUCCESS) {
            stream->ready = true;
            stream->running = true;
            r = ma_device_start(&stream->device);
        }
        if (r != MA_SUCCESS) {
            fault = faultOf(r);
            return nullptr;
        }
        fault = Fault::None;
        return stream;
    }

    std::string defaultId(Kind kind) override {
        ma_device_info info{};
        if (!m_ready || ma_context_get_device_info(&m_context, kind == Kind::Microphone ? ma_device_type_capture
                                                   : ma_device_type_playback, nullptr, &info) != MA_SUCCESS)
            return {};
        return idText(info.id, m_context.backend);
    }

    std::vector<VoiceEngine::Device> list(Kind kind) override {
        std::vector<VoiceEngine::Device> out;
        if (m_ready)
            each(kind == Kind::Microphone ? ma_device_type_capture : ma_device_type_playback,
                 [&](const ma_device_info& info) {
                     out.push_back({idText(info.id, m_context.backend), info.name[0] ? info.name : "Microphone"});
                 });
        return out;
    }

private:
    template <class F> void each(ma_device_type type, F f) {
        struct Pack { F& f; ma_device_type type; } pack{f, type};
        ma_context_enumerate_devices(&m_context, [](ma_context*, ma_device_type t, const ma_device_info* info, void* user) {
            auto* p = static_cast<Pack*>(user);
            if (t == p->type)
                p->f(*info);
            return static_cast<ma_bool32>(MA_TRUE);
        }, &pack);
    }

    ma_context m_context{};
    bool m_ready = false;
};

}

std::unique_ptr<VoiceIo> VoiceIo::system() {
    return std::make_unique<MaIo>(TestMode());
}
