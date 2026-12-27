#include "VideoSurface.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QExposeEvent>
#include <QGuiApplication>
#include <QRunnable>
#include <QSemaphore>
#include <QSGRendererInterface>
#include <QThread>
#include <QTimer>
#include <private/qquickitem_p.h>
#include <rhi/qrhi.h>

#include <d3d11_4.h>
#include <dxgi.h>
#include <mpv/client.h>
#include <mpv/render_d3d11.h>
#include <wrl/client.h>

#include "FilmNode.h"
#include "PlayerLog.h"
#include "VideoItem.h"

using Microsoft::WRL::ComPtr;

static qint64 nowMs() {
    static QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }();
    return t.elapsed();
}

// ---------------------------------------------------------------- FilmTexture

FilmTexture::FilmTexture() {
    setFiltering(QSGTexture::Linear);
    setHorizontalWrapMode(QSGTexture::ClampToEdge);
    setVerticalWrapMode(QSGTexture::ClampToEdge);
}
FilmTexture::~FilmTexture() = default;

bool FilmTexture::resize(QRhi* rhi, ID3D11DeviceContext* dc, QSize size) {
    if (m_texture && m_size == size) return false;
    // 8 bits, like the window: mpv then dithers to exactly what the screen gets. With more bits
    // here Qt would cut them off afterwards and skies would show bands.
    std::unique_ptr<QRhiTexture> t(rhi->newTexture(QRhiTexture::RGBA8, size, 1, QRhiTexture::RenderTarget));
    if (!t->create()) return false;
    ComPtr<ID3D11Device> dev;
    dc->GetDevice(&dev);
    ComPtr<ID3D11RenderTargetView> view;
    auto* native = reinterpret_cast<ID3D11Texture2D*>(t->nativeTexture().object);
    if (SUCCEEDED(dev->CreateRenderTargetView(native, nullptr, &view))) {
        const float black[4]{0, 0, 0, 1};
        dc->ClearRenderTargetView(view.Get(), black);
    }
    // Not freed before this frame has run: the blur behind the panels, a shader or a layer may
    // have recorded passes that read the old one.
    if (m_texture) m_texture.release()->deleteLater();
    m_texture = std::move(t);
    m_size = size;
    return true;
}

// ---------------------------------------------------------------- Direct3D helpers

struct VideoSurface::Gpu3d {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    QRhi* rhi = nullptr;

    // GPU time of mpv's work, read back a few frames later so nothing waits.
    struct Timer { ComPtr<ID3D11Query> disjoint, begin, end; bool busy = false; };
    Timer timers[6];
    int timer = 0;

    void timerBegin() {
        Timer& t = timers[timer];
        if (t.busy) return;
        if (!t.end) {
            D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, s{D3D11_QUERY_TIMESTAMP, 0};
            if (FAILED(device->CreateQuery(&d, &t.disjoint)) || FAILED(device->CreateQuery(&s, &t.begin)) ||
                FAILED(device->CreateQuery(&s, &t.end))) { t.end.Reset(); return; }
        }
        dc->Begin(t.disjoint.Get());
        dc->End(t.begin.Get());
    }
    void timerEnd() {
        Timer& t = timers[timer];
        if (t.busy || !t.end) return;
        dc->End(t.end.Get());
        dc->End(t.disjoint.Get());
        t.busy = true;
        timer = (timer + 1) % int(std::size(timers));
    }
    int timerRead() { // microseconds, -1 = nothing new
        int us = -1;
        for (Timer& t : timers) {
            if (!t.busy) continue;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
            UINT64 a = 0, b = 0;
            if (dc->GetData(t.disjoint.Get(), &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
            t.busy = false;
            if (dc->GetData(t.begin.Get(), &a, sizeof a, 0) == S_OK && dc->GetData(t.end.Get(), &b, sizeof b, 0) == S_OK &&
                !dj.Disjoint && dj.Frequency && b >= a)
                us = int((b - a) * 1000000 / dj.Frequency);
        }
        return us;
    }

    // Shrinks the film on the GPU (mip chain), so only a small picture is read back.
    ComPtr<ID3D11Texture2D> mips;
    ComPtr<ID3D11ShaderResourceView> mipsView;
    QSize mipsSize;
    struct Copy { ComPtr<ID3D11Texture2D> staging; QSize size; std::vector<Request> requests; bool color = false; };
    std::vector<Copy> copies;
    int levelSize(int full, int level) const { return std::max(1, full >> level); }
};

// ---------------------------------------------------------------- Waking the render thread

class VideoSurface::Job : public QRunnable {
public:
    explicit Job(std::shared_ptr<VideoSurface> s) : m_surface(std::move(s)) {}
    ~Job() override { if (!m_ran) m_surface->m_queued = false; } // dropped: the window is not exposed
    void run() override { m_ran = true; m_surface->renderJob(); }

private:
    std::shared_ptr<VideoSurface> m_surface;
    bool m_ran = false;
};

VideoSurface::VideoSurface() = default;

void VideoSurface::start(mpv_handle* mpv) {
    m_mpv = mpv;
    if (qApp) qApp->installEventFilter(this);
}

VideoSurface::~VideoSurface() = default;

void VideoSurface::post(std::function<void()> f) {
    if (!qApp || QCoreApplication::closingDown()) return;
    QMetaObject::invokeMethod(this, std::move(f), Qt::QueuedConnection);
}

void VideoSurface::wake() {
    if (m_queued.exchange(true)) return;
    {
        std::lock_guard lock(m_wake);
        if (m_window && m_mode == Direct) {
            m_window->scheduleRenderJob(new Job(shared_from_this()), QQuickWindow::NoStage);
            return;
        }
    }
    post([this] { guiWake(); });
}

void VideoSurface::guiWake() {
    m_queued = false;
    if (m_mode == Hidden) {
        // The render thread sleeps while hidden, so this is the only user of the context.
        if (std::unique_lock lock(m_render, std::try_to_lock); lock.owns_lock()) skip();
        else QTimer::singleShot(5, this, [this] { wake(); });
    } else if (m_item) {
        m_item->update();
    }
}

void VideoSurface::skip() {
    if (!m_ctx) return;
    if (!(mpv_render_context_update(m_ctx) & MPV_RENDER_UPDATE_FRAME)) return;
    int yes = 1, no = 0;
    mpv_render_param p[]{{MPV_RENDER_PARAM_SKIP_RENDERING, &yes}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &no}, {}};
    mpv_render_context_render(m_ctx, p);
    mpv_render_context_report_swap(m_ctx);
}

// scheduleRenderJob walks the render loop's list of windows, which the GUI thread changes when
// a Quick window appears or goes. Film frames use it from mpv's thread only while the film's
// window is the only one, so the list cannot change under it.
void VideoSurface::addOther(QObject* window) {
    if (window == m_window || m_others.contains(window) || !qobject_cast<QQuickWindow*>(window)) return;
    m_others.insert(window);
    connect(window, &QObject::destroyed, this, [this](QObject* o) { m_others.remove(o); updateMode(); });
    updateMode();
}

bool VideoSurface::eventFilter(QObject* object, QEvent* event) {
    if (!object->isWindowType()) return false;
    switch (event->type()) {
    case QEvent::PlatformSurface:
        if (static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated)
            addOther(object);
        break;
    case QEvent::Expose:
    case QEvent::Show:
    case QEvent::Hide:
        if (object == m_window) QMetaObject::invokeMethod(this, [this] { updateMode(); }, Qt::QueuedConnection);
        break;
    default: break;
    }
    return false;
}

void VideoSurface::updateMode() {
    int mode = Hidden;
    if (m_window && m_item && m_window->isExposed()) {
        const auto* p = QQuickItemPrivate::get(m_item);
        const bool used = m_item->isVisible() || (p->extra.isAllocated() && p->extra->effectRefCount > 0);
        if (used) mode = m_threaded && m_others.isEmpty() ? Direct : Gui;
    }
    int before;
    {
        std::lock_guard lock(m_wake);
        before = m_mode.exchange(mode);
    }
    if (before == mode) return;
    if (before == Hidden) redraw(); // what was decoded meanwhile
    else wake();                    // a frame may wait for the way that just closed
}

void VideoSurface::redraw() {
    m_force = true;
    if (m_item) m_item->update();
}

void VideoSurface::attach(VideoItem* item, QQuickWindow* window) {
    m_item = item;
    if (m_window == window) { updateMode(); return; }
    {
        std::lock_guard lock(m_wake);
        m_window = window;
        m_mode = Hidden;
    }
    m_others.remove(window);
    for (QWindow* w : QGuiApplication::allWindows())
        if (w != window && w->handle()) addOther(w);
    const std::weak_ptr<VideoSurface> weak = weak_from_this();
    // Both come from the render thread and must be handled there.
    connect(window, &QQuickWindow::sceneGraphInvalidated, this, [weak, window] {
        if (auto s = weak.lock(); s && s->m_ctxWindow == window) s->releaseContext();
    }, Qt::DirectConnection);
    connect(window, &QQuickWindow::frameSwapped, this, [weak, window] {
        auto s = weak.lock();
        if (!s || s->m_window != window || !s->m_swapPending.exchange(false)) return;
        std::lock_guard lock(s->m_render);
        if (s->m_ctx) mpv_render_context_report_swap(s->m_ctx);
    }, Qt::DirectConnection);
    connect(window, &QObject::destroyed, this, [this](QObject* o) {
        std::lock_guard lock(m_wake);
        if (m_window == o) { m_window = nullptr; m_mode = Hidden; }
    }, Qt::DirectConnection);
    updateMode();
}

void VideoSurface::detach(VideoItem* item) {
    if (m_item != item) return;
    m_item = nullptr;
    updateMode();
}

void VideoSurface::setMediaOpen(bool open) {
    if (open) m_firstPicture = true;
    if (m_mediaOpen.exchange(open) != open) redraw();
}

// ---------------------------------------------------------------- Render thread

void VideoSurface::ensureContext(QQuickWindow*) {
    if (!m_mpv || m_ctx || m_needContext.exchange(true)) return;
    // After this frame rather than inside it: the GUI thread waits for this one, and starting
    // mpv's renderer takes a while.
    m_window->scheduleRenderJob(new Job(shared_from_this()), QQuickWindow::NoStage);
}

void VideoSurface::createContext() {
    mpv_handle* mpv = m_mpv;
    if (!mpv || !m_window) return;
    auto* ri = m_window->rendererInterface();
    auto* device = ri->graphicsApi() == QSGRendererInterface::Direct3D11
                       ? static_cast<ID3D11Device*>(ri->getResource(m_window, QSGRendererInterface::DeviceResource)) : nullptr;
    if (!device) {
        qCWarning(lcPlayer) << "no Direct3D 11 device: the picture cannot be shown";
        return;
    }
    // mpv's decoder threads share this device. mpv switches the locking on when the first of them
    // starts; until then nothing would keep it and this thread apart.
    if (ComPtr<ID3D11Multithread> locking; SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&locking)))) locking->SetMultithreadProtected(TRUE);
    auto d = std::make_unique<Gpu3d>();
    d->device = device;
    device->GetImmediateContext(&d->dc);
    d->rhi = m_window->rhi();
    Gpu gpu;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) {
        DXGI_ADAPTER_DESC desc{};
        adapter->GetDesc(&desc);
        gpu = {QString::fromWCharArray(desc.Description).trimmed(), desc.DedicatedVideoMemory, desc.VendorId == 0x1414};
    }

    mpv_d3d11_init_params init{device};
    mpv_render_param p[]{{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_D3D11)},
                         {MPV_RENDER_PARAM_D3D11_INIT_PARAMS, &init},
                         {MPV_RENDER_PARAM_RENDERER, const_cast<char*>(MPV_RENDER_RENDERER_GPU_NEXT)}, {}};
    mpv_render_context* ctx = nullptr;
    d->dc->ClearState();
    int e = mpv_render_context_create(&ctx, mpv, p);
    if (e < 0) {
        p[2] = {};
        e = mpv_render_context_create(&ctx, mpv, p); // very old GPUs: mpv's older renderer
    }
    d->dc->ClearState();
    if (e < 0) {
        qCWarning(lcPlayer) << "mpv cannot draw on this GPU:" << gpu.name << mpv_error_string(e);
        return;
    }
    {
        std::lock_guard lock(m_render);
        m_ctx = ctx;
        m_ctxWindow = m_window;
        m_3d = std::move(d);
    }
    m_threaded = QThread::currentThread() != qApp->thread();
    mpv_render_context_set_update_callback(ctx, [](void* s) { static_cast<VideoSurface*>(s)->wake(); }, this);
    qCInfo(lcPlayer) << "drawing on" << gpu.name;
    post([this, gpu] {
        m_gpu = gpu;
        m_ready = true;
        updateMode();
        emit readyChanged(true);
        redraw();
    });
}

void VideoSurface::releaseContext() {
    mpv_render_context* ctx;
    std::unique_ptr<Gpu3d> d;
    {
        std::lock_guard lock(m_render);
        ctx = std::exchange(m_ctx, nullptr);
        d = std::move(m_3d);
        if (m_node) m_node->dropPicture(); // only when mpv ends before the window does
        m_texture.reset();
        m_needContext = false;
    }
    m_swapPending = false;
    if (ctx) {
        // Ends mpv's video output and decoder first, so this can take a few frames.
        mpv_render_context_set_update_callback(ctx, nullptr, nullptr);
        if (d) d->dc->ClearState();
        mpv_render_context_free(ctx);
        if (d) d->dc->ClearState();
        if (!QCoreApplication::closingDown())
            post([this] { if (m_ctx) return; m_ready = false; emit readyChanged(false); });
    }
    if (d)
        for (auto& c : d->copies)
            for (auto& r : c.requests) post([done = std::move(r.done)] { done({}); });
}

void VideoSurface::shutdown() {
    m_mpv = nullptr; // no new context from here on
    if (qApp) qApp->removeEventFilter(this);
    // While the window lives, its render thread may be drawing right now: let that thread clean up.
    // A job of a window that is not on screen is dropped, and then nobody else uses the device.
    if (m_ctx && m_threaded && m_window && m_ctxWindow == m_window) {
        struct Last : QRunnable {
            std::shared_ptr<VideoSurface> surface;
            std::shared_ptr<QSemaphore> done;
            ~Last() override { done->release(); }
            void run() override { surface->releaseContext(); }
        };
        auto* job = new Last;
        job->surface = shared_from_this();
        const auto done = job->done = std::make_shared<QSemaphore>();
        m_window->scheduleRenderJob(job, QQuickWindow::NoStage);
        done->tryAcquire(1, 3000);
    }
    {
        std::lock_guard lock(m_wake);
        m_mode = Hidden;
        m_window = nullptr;
    }
    releaseContext();
}

void VideoSurface::renderJob() {
    m_queued = false;
    if (m_needContext && !m_ctx) createContext();
    bool drew = false;
    {
        std::lock_guard lock(m_render);
        if (!m_ctx) return;
        if (m_node && m_texture && m_mediaOpen) drew = draw(false);
        else skip();
        finishCaptures(false);
    }
    if (drew && m_node && m_node->pictureChanged()) m_window->update();
}

bool VideoSurface::drawForScene(QSize size, QQuickWindow* window) {
    std::lock_guard lock(m_render);
    if (!m_ctx || !m_3d) return false;
    if (!m_mediaOpen) size = QSize(2, 2); // nothing to show: give the memory back
    if (!m_texture) m_texture = std::make_unique<FilmTexture>();
    QElapsedTimer t;
    t.start();
    const bool resized = m_texture->resize(window->rhi(), m_3d->dc.Get(), size);
    if (!m_mediaOpen) { skip(); return resized; }
    const bool drew = draw(m_force.exchange(false) || resized);
    if (resized) {
        const qint64 us = t.nsecsElapsed() / 1000;
        ++meter.resizes;
        meter.resizeUs += us;
        if (us > meter.worstResizeUs) meter.worstResizeUs = us;
        if (us > 30000) qCDebug(lcPlayer) << "slow at the new size" << size << us / 1000 << "ms";
    }
    return drew || resized;
}

// With many films mpv builds a new scaling program for every size the picture has not had before,
// and that takes up to half a second in which everything stands still. So the sizes that one click can bring
// (chat beside the film, full screen) are drawn once, unseen, together with the first picture.
// Afterwards mpv has them on disk and this takes a few milliseconds.
void VideoSurface::rehearse(int count) {
    const QSize now = m_texture->textureSize();
    std::vector<QSize> done{now};
    int no = 0;
    const auto drawTo = [&](ID3D11Texture2D* texture) {
        mpv_d3d11_fbo target{reinterpret_cast<void*>(texture)};
        mpv_render_param p[]{{MPV_RENDER_PARAM_D3D11_FBO, &target}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &no}, {}};
        m_3d->dc->ClearState();
        mpv_render_context_render(m_ctx, p);
        m_3d->dc->ClearState();
    };
    QElapsedTimer t;
    t.start();
    for (const QSize& s : m_coming) {
        if (--count < 0) break;
        if (s.width() < 64 || s.height() < 64 || s.width() > 8192 || s.height() > 8192) continue;
        if (std::find(done.begin(), done.end(), s) != done.end()) continue;
        done.push_back(s);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = UINT(s.width()); desc.Height = UINT(s.height());
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> scrap;
        if (FAILED(m_3d->device->CreateTexture2D(&desc, nullptr, &scrap))) break;
        drawTo(scrap.Get());
    }
    // The real size last: mpv places subtitles and reports the picture's position by it.
    if (done.size() > 1) drawTo(reinterpret_cast<ID3D11Texture2D*>(m_texture->rhiTexture()->nativeTexture().object));
    qCDebug(lcPlayer) << "made ready for" << done.size() - 1 << "more sizes in" << t.elapsed() << "ms";
}

bool VideoSurface::draw(bool force) {
    const uint64_t flags = mpv_render_context_update(m_ctx);
    if (!(flags & MPV_RENDER_UPDATE_FRAME) && !force) return false;
    mpv_render_frame_info info{};
    mpv_render_context_get_info(m_ctx, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info});

    QElapsedTimer t;
    t.start();
    mpv_d3d11_fbo target{reinterpret_cast<void*>(m_texture->rhiTexture()->nativeTexture().object)};
    int no = 0;
    mpv_render_param p[]{{MPV_RENDER_PARAM_D3D11_FBO, &target}, {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &no}, {}};
    // mpv neither expects nor restores Qt's state.
    m_3d->dc->ClearState();
    if (const int us = m_3d->timerRead(); us >= 0) { m_gpuUs = us; meter.gpuUs += us; ++meter.gpuFrames; }
    m_3d->timerBegin();
    const int e = mpv_render_context_render(m_ctx, p);
    m_3d->timerEnd();
    m_3d->dc->ClearState();
    if (e < 0) qCWarning(lcPlayer) << "drawing failed:" << mpv_error_string(e);
    m_renderUs = int(t.nsecsElapsed() / 1000);
    meter.cpuUs += m_renderUs;
    if (m_renderUs > meter.worstUs) meter.worstUs = m_renderUs.load();
    m_swapPending = true;
    // Everything else repeats what was there: the last frame, or black when there was none yet.
    const bool isNew = (info.flags & MPV_RENDER_FRAME_INFO_PRESENT) && !(info.flags & MPV_RENDER_FRAME_INFO_REDRAW);
    if (isNew) ++m_drawn;
    if (isNew && m_firstPicture.exchange(false)) m_unrehearsed = 99;
    if (!m_firstPicture && (info.flags & MPV_RENDER_FRAME_INFO_PRESENT))
        if (const int n = m_unrehearsed.exchange(0)) rehearse(n);
    capture();

    // The GUI is told about every frame only if someone listens; otherwise now and then, for
    // "showing". It must not wake up 60 times a second for nothing.
    if (!m_node->pictureShown() || (isNew && m_frameSignal)) post([this] { emit frameDrawn(); });
    return true;
}

// ---------------------------------------------------------------- Small copies of the picture

void VideoSurface::grab(QSize max, std::function<void(QImage)> done) {
    if (!m_ready || !shown() || !m_mediaOpen) {
        QMetaObject::invokeMethod(this, [done = std::move(done)] { done({}); }, Qt::QueuedConnection);
        return;
    }
    {
        std::lock_guard lock(m_captureLock);
        m_requests.push_back({max, std::move(done)});
    }
    redraw();
}

void VideoSurface::capture() {
    const bool color = m_colorWanted && nowMs() - m_lastColor >= 1000;
    std::lock_guard lock(m_captureLock);
    m_pixels = m_texture->textureSize();
    if (!color && m_requests.empty()) return;
    QRect film = m_filmRect.isEmpty() ? QRect(QPoint(), m_pixels) : m_filmRect.intersected(QRect(QPoint(), m_pixels));
    if (film.isEmpty()) film = QRect(QPoint(), m_pixels);
    if (color) m_lastColor = nowMs();

    QSize want(48, 27);
    for (const Request& r : m_requests) want = want.expandedTo(r.max.isEmpty() ? film.size() : r.max);
    want = film.size().scaled(want, Qt::KeepAspectRatio).expandedTo({1, 1});
    int level = 0;
    while (film.width() >> (level + 1) >= want.width() && film.height() >> (level + 1) >= want.height()) ++level;

    auto& d = *m_3d;
    if (!d.mips || d.mipsSize != film.size()) {
        d.mips.Reset(); d.mipsView.Reset();
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = UINT(film.width()); desc.Height = UINT(film.height());
        desc.MipLevels = 0; desc.ArraySize = 1; desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(d.device->CreateTexture2D(&desc, nullptr, &d.mips)) ||
            FAILED(d.device->CreateShaderResourceView(d.mips.Get(), nullptr, &d.mipsView))) return;
        d.mipsSize = film.size();
    }
    const D3D11_BOX box{UINT(film.left()), UINT(film.top()), 0, UINT(film.right() + 1), UINT(film.bottom() + 1), 1};
    d.dc->CopySubresourceRegion(d.mips.Get(), 0, 0, 0, 0,
                                reinterpret_cast<ID3D11Texture2D*>(m_texture->rhiTexture()->nativeTexture().object), 0, &box);
    if (level) d.dc->GenerateMips(d.mipsView.Get());

    Gpu3d::Copy copy;
    copy.size = {d.levelSize(film.width(), level), d.levelSize(film.height(), level)};
    copy.color = color;
    copy.requests = std::move(m_requests);
    m_requests.clear();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = UINT(copy.size.width()); desc.Height = UINT(copy.size.height());
    desc.MipLevels = 1; desc.ArraySize = 1; desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (SUCCEEDED(d.device->CreateTexture2D(&desc, nullptr, &copy.staging)))
        d.dc->CopySubresourceRegion(copy.staging.Get(), 0, 0, 0, 0, d.mips.Get(), UINT(level), nullptr);
    d.copies.push_back(std::move(copy));
    // Reading now would wait for the GPU. It is done by the next frame, or shortly when paused.
    post([this] {
        QTimer::singleShot(20, this, [this] {
            if (m_mode != Direct) { redraw(); return; }
            std::lock_guard l(m_wake);
            if (m_window) m_window->scheduleRenderJob(new Job(shared_from_this()), QQuickWindow::NoStage);
        });
    });
}

void VideoSurface::finishCaptures(bool) {
    auto& d = *m_3d;
    for (size_t i = 0; i < d.copies.size();) {
        auto& c = d.copies[i];
        QImage image;
        D3D11_MAPPED_SUBRESOURCE map{};
        const HRESULT hr = c.staging ? d.dc->Map(c.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map) : E_FAIL;
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) { ++i; continue; }
        if (SUCCEEDED(hr)) {
            image = QImage(static_cast<const uchar*>(map.pData), c.size.width(), c.size.height(), int(map.RowPitch),
                           QImage::Format_RGBX8888).copy();
            d.dc->Unmap(c.staging.Get(), 0);
        }
        if (c.color && !image.isNull())
            post([this, image] { emit colorSampled(image); });
        for (Request& r : c.requests)
            post([image, r = std::move(r)] {
                r.done(image.isNull() || r.max.isEmpty() || (image.width() <= r.max.width() && image.height() <= r.max.height())
                           ? image : image.scaled(r.max, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            });
        d.copies.erase(d.copies.begin() + qsizetype(i));
    }
}
