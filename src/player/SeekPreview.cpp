#include "SeekPreview.h"

#include <QCache>
#include <QCoreApplication>
#include <QImage>
#include <QMutex>
#include <QQmlEngine>
#include <QQuickImageProvider>

#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <mpv/client.h>
#include <mpv/render_d3d11.h>
#include <wrl/client.h>

#include "PlayerLog.h"

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------- Finished pictures

namespace {

QMutex g_lock;
QCache<QString, QImage> g_pictures(24 * 1024); // KiB, least recently used goes first

class Provider : public QQuickImageProvider {
public:
    Provider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& wanted) override {
        QImage im;
        {
            QMutexLocker l(&g_lock);
            if (const QImage* p = g_pictures.object(id)) im = *p;
        }
        if (size) *size = im.size();
        return im.isNull() || wanted.isEmpty() ? im : im.scaled(wanted, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
};

constexpr int kWidth = 384;
constexpr auto kIdle = std::chrono::seconds(12);

} // namespace

void addPreviewProvider(QQmlEngine* engine) {
    if (engine && !engine->imageProvider(QStringLiteral("preview"))) engine->addImageProvider(QStringLiteral("preview"), new Provider);
}

// ---------------------------------------------------------------- The second mpv

struct SeekPreview::Worker : std::enable_shared_from_this<SeekPreview::Worker> {
    struct Film { QString path, proxy; QSize shape; bool stream = false; quint64 no = 0; };
    struct Wish { double time = 0; qint64 bucket = 0; quint64 film = 0; };

    // Shared with the GUI thread.
    std::mutex lock;
    std::condition_variable changed;
    Film film;
    std::optional<Wish> wish;
    bool quit = false, running = false;
    std::atomic<bool> alive{false};
    SeekPreview* owner = nullptr; // GUI thread only
    QString shaderCache;

    // The worker's own.
    mpv_handle* mpv = nullptr;
    mpv_render_context* ctx = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11Texture2D> target, staging;
    QSize size;
    std::atomic<bool> frame{false};
    quint64 opened = 0;
    bool loaded = false;

    bool start();
    void end();
    bool stopNow() { std::lock_guard l(lock); return quit; }
    bool outdated(quint64 no) { std::lock_guard l(lock); return quit || film.no != no; }
    void loop();
    QImage picture(const Film& f, double time);
    void draw();
    bool setSize(QSize s);
};

bool SeekPreview::Worker::start() {
    if (mpv) return true;
    const UINT flags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &dc)) &&
        FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &dc)))
        return false;
    ComPtr<IDXGIDevice> dxgi;
    if (SUCCEEDED(device.As(&dxgi))) dxgi->SetGPUThreadPriority(-4); // the film comes first
    mpv = mpv_create();
    if (!mpv) return false;
    static constexpr const char* options[][2]{
        {"config", "no"}, {"terminal", "no"}, {"load-scripts", "no"}, {"osc", "no"}, {"ytdl", "no"}, {"input-builtin-bindings", "no"},
        {"load-stats-overlay", "no"}, {"load-console", "no"}, {"load-osd-console", "no"}, {"load-auto-profiles", "no"}, {"load-select", "no"},
        {"load-positioning", "no"}, {"load-commands", "no"}, {"media-controls", "no"}, {"resume-playback", "no"},
        {"idle", "yes"}, {"pause", "yes"}, {"keep-open", "yes"}, {"vo", "libmpv"}, {"ao", "null"}, {"aid", "no"}, {"sid", "no"},
        {"sub-auto", "no"}, {"cover-art-auto", "no"}, {"osd-level", "0"}, {"hwdec", "auto-safe"}, {"vd-lavc-threads", "2"},
        {"vd-lavc-fast", "yes"}, {"vd-lavc-skiploopfilter", "all"}, {"hr-seek", "no"}, {"cache", "no"}, {"demuxer-max-bytes", "8MiB"},
        {"demuxer-max-back-bytes", "0"}, {"demuxer-readahead-secs", "0"}, {"network-timeout", "5"}, {"curl-connect-timeout", "4"},
        {"video-timing-offset", "0"}, {"scale", "bilinear"}, {"dscale", "bilinear"}, {"correct-downscaling", "yes"},
        {"linear-downscaling", "no"}, {"hdr-compute-peak", "no"}, {"dither", "no"}, {"background", "color"}, {"background-color", "#FF000000"}};
    for (const auto& o : options)
        if (const int e = mpv_set_option_string(mpv, o[0], o[1]); e < 0) qCWarning(lcPlayer) << "preview:" << o[0] << mpv_error_string(e);
    mpv_set_option_string(mpv, "gpu-shader-cache-dir", shaderCache.toUtf8());
    mpv_d3d11_init_params init{device.Get()};
    mpv_render_param p[]{{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_D3D11)}, {MPV_RENDER_PARAM_D3D11_INIT_PARAMS, &init}, {}};
    if (mpv_initialize(mpv) < 0 || mpv_render_context_create(&ctx, mpv, p) < 0) { end(); return false; }
    mpv_render_context_set_update_callback(ctx, [](void* w) { static_cast<Worker*>(w)->frame = true; }, this);
    opened = 0;
    alive = true;
    return true;
}

void SeekPreview::Worker::end() {
    if (ctx) {
        mpv_render_context_set_update_callback(ctx, nullptr, nullptr);
        mpv_render_context_free(std::exchange(ctx, nullptr));
    }
    if (mpv) mpv_terminate_destroy(std::exchange(mpv, nullptr));
    target.Reset(); staging.Reset(); dc.Reset(); device.Reset();
    size = {};
    loaded = false;
    alive = false;
}

bool SeekPreview::Worker::setSize(QSize s) {
    if (target && s == size) return true;
    target.Reset(); staging.Reset();
    D3D11_TEXTURE2D_DESC d{};
    d.Width = UINT(s.width()); d.Height = UINT(s.height());
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &target))) return false;
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    size = s;
    return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging));
}

void SeekPreview::Worker::draw() {
    mpv_d3d11_fbo fbo{target.Get()};
    int no = 0;
    mpv_render_param p[]{{MPV_RENDER_PARAM_D3D11_FBO, &fbo}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &no}, {}};
    mpv_render_context_render(ctx, p);
}

// Seeks to the key frame at or before the time and brings its picture back. Empty if it failed,
// took too long, or the film was closed meanwhile.
QImage SeekPreview::Worker::picture(const Film& f, double time) {
    if (!start()) return {};
    const QSize s = f.shape.isEmpty() ? QSize(kWidth, kWidth * 9 / 16) : f.shape.scaled(kWidth, kWidth, Qt::KeepAspectRatio);
    if (!setSize(s.expandedTo({16, 16}))) return {};
    const QByteArray at = QByteArray::number(time, 'f', 3);
    bool seeking = false, landed = false, drawn = false;
    if (opened != f.no) {
        opened = f.no;
        loaded = false;
        const QByteArray path = f.path.toUtf8(), proxy = f.proxy.toUtf8(), start = "start=" + at;
        const char* px = proxy.constData();
        mpv_set_property_async(mpv, 0, "http-proxy", MPV_FORMAT_STRING, &px);
        const char* c[]{"loadfile", path.constData(), "replace", "-1", start.constData(), nullptr};
        mpv_command_async(mpv, 0, c);
        seeking = true; // the start position is the first seek
    } else if (!loaded) {
        return {};
    } else {
        const char* c[]{"seek", at.constData(), "absolute+keyframes", nullptr};
        mpv_command_async(mpv, 1, c);
    }
    QElapsedTimer t;
    t.start();
    qint64 landedAt = 0;
    const int limit = f.stream ? 6000 : 3000;
    while (t.elapsed() < limit) {
        const mpv_event* e = mpv_wait_event(mpv, 0.004);
        if (e->event_id == MPV_EVENT_FILE_LOADED) loaded = true;
        if (e->event_id == MPV_EVENT_SEEK) seeking = true;
        if (e->event_id == MPV_EVENT_COMMAND_REPLY && e->error < 0) return {};
        if (e->event_id == MPV_EVENT_END_FILE && static_cast<mpv_event_end_file*>(e->data)->reason == MPV_END_FILE_REASON_ERROR) return {};
        if (e->event_id == MPV_EVENT_PLAYBACK_RESTART && seeking && loaded) { landed = true; landedAt = t.elapsed(); }
        // mpv waits for its frames to be taken, also for those on the way.
        if (frame.exchange(false) && (mpv_render_context_update(ctx) & MPV_RENDER_UPDATE_FRAME)) { draw(); drawn = seeking; }
        if (landed && (drawn || t.elapsed() - landedAt > 60)) break;
        if (e->event_id == MPV_EVENT_NONE && outdated(f.no)) return {};
    }
    if (!landed) return {};
    if (!drawn) draw();
    dc->CopyResource(staging.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(dc->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
    const QImage im = QImage(static_cast<const uchar*>(m.pData), size.width(), size.height(), int(m.RowPitch), QImage::Format_RGBX8888)
                          .convertToFormat(QImage::Format_RGB32);
    dc->Unmap(staging.Get(), 0);
    return im;
}

void SeekPreview::Worker::loop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::unique_lock l(lock);
    while (!quit) {
        if (!wish) {
            if (mpv && opened && opened != film.no) { // the film was closed: release its file
                opened = 0;
                loaded = false;
                const char* c[]{"stop", nullptr};
                mpv_command_async(mpv, 0, c);
            }
            const bool woken = changed.wait_for(l, kIdle, [&] { return quit || wish || (opened && opened != film.no); });
            if (!woken) {
                running = false; // the next request starts another thread
                l.unlock();
                end();
                return;
            }
            continue;
        }
        const Wish w = *wish;
        wish.reset();
        if (w.film != film.no) continue;
        const Film f = film;
        l.unlock();
        QElapsedTimer t;
        t.start();
        const QImage im = picture(f, w.time);
        const qint64 took = t.elapsed();
        if (qApp && !stopNow()) QMetaObject::invokeMethod(qApp, [self = shared_from_this(), im, w, took, stream = f.stream] {
            SeekPreview* o = self->owner;
            if (!o || o->m_film != w.film) return;
            if (stream && (im.isNull() || took > 4000)) o->m_slow = true;
            if (im.isNull()) return;
            const QString token = QStringLiteral("%1-%2").arg(w.film).arg(w.bucket);
            {
                QMutexLocker l(&g_lock);
                g_pictures.insert(token, new QImage(im), int(im.sizeInBytes() / 1024));
            }
            emit o->ready(w.time, QStringLiteral("image://preview/") + token);
        }, Qt::QueuedConnection);
        l.lock();
    }
    running = false;
    l.unlock();
    end();
}

SeekPreview::SeekPreview(const QString& shaderCache) : m_worker(std::make_shared<Worker>()), m_shaderCache(shaderCache) {
    m_worker->owner = this;
    m_worker->shaderCache = shaderCache;
}

SeekPreview::~SeekPreview() {
    m_worker->owner = nullptr;
    {
        std::lock_guard l(m_worker->lock);
        m_worker->quit = true;
    }
    m_worker->changed.notify_all();
    // Usually a few milliseconds. A stuck network source is left to finish by itself; the thread
    // keeps everything it needs.
    for (int i = 0; i < 100; ++i) {
        {
            std::lock_guard l(m_worker->lock);
            if (!m_worker->running && !m_worker->alive) return;
        }
        Sleep(10);
    }
}

bool SeekPreview::alive() const { return m_worker->alive; }

void SeekPreview::open(const QString& path, double duration, QSize shape, bool stream, const QString& proxy) {
    static quint64 count = 0;
    m_path = path;
    m_duration = duration;
    // Neighbouring places share a picture: more would not be seen, only decoded.
    m_step = std::clamp(duration / 300, 1.0, 10.0);
    m_film = ++count;
    m_slow = false;
    std::lock_guard l(m_worker->lock);
    m_worker->film = {path, proxy, shape, stream, m_film};
    m_worker->wish.reset();
}

void SeekPreview::close() {
    if (m_path.isEmpty()) return;
    m_path.clear();
    m_film = 0;
    {
        std::lock_guard l(m_worker->lock);
        m_worker->film = {};
        m_worker->wish.reset();
    }
    m_worker->changed.notify_all();
}

void SeekPreview::request(double time) {
    if (m_path.isEmpty() || m_slow || !std::isfinite(time)) return;
    time = std::clamp(time, 0.0, std::max(0.0, m_duration));
    const qint64 bucket = qint64(time / m_step);
    const QString token = QStringLiteral("%1-%2").arg(m_film).arg(bucket);
    bool known;
    {
        QMutexLocker l(&g_lock);
        known = g_pictures.object(token) != nullptr;
    }
    if (known) { emit ready(time, QStringLiteral("image://preview/") + token); return; }
    std::unique_lock l(m_worker->lock);
    m_worker->wish = Worker::Wish{time, bucket, m_film}; // only the newest place matters
    if (!m_worker->running) {
        m_worker->running = true;
        l.unlock();
        std::thread([w = m_worker] { w->loop(); }).detach();
    } else {
        l.unlock();
        m_worker->changed.notify_all();
    }
}
