#pragma once

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QRect>
#include <QSGTexture>
#include <QSet>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

struct mpv_handle;
struct mpv_render_context;
struct ID3D11DeviceContext;
class FilmNode;
class QRhiTexture;
class VideoItem;

// The film's texture as the scene graph sees it. The object stays the same while the pixels
// behind it are replaced on a resize, so shaders that sample it never hold a dead pointer.
class FilmTexture : public QSGTexture {
public:
    FilmTexture();
    ~FilmTexture() override;
    qint64 comparisonKey() const override { return qint64(m_texture.get()); }
    QRhiTexture* rhiTexture() const override { return m_texture.get(); }
    QSize textureSize() const override { return m_size; }
    bool hasAlphaChannel() const override { return false; }
    bool hasMipmaps() const override { return false; }
    bool resize(QRhi* rhi, ID3D11DeviceContext* dc, QSize size);

private:
    std::unique_ptr<QRhiTexture> m_texture;
    QSize m_size;
};

// Owns mpv's render context and draws the film on Qt's own Direct3D device.
//
// mpv says from one of its threads that a frame is ready. When possible the scene graph's render
// thread is woken directly, so a busy GUI thread cannot make the film stutter and film frames
// never make the GUI thread wait. A hidden window still takes frames (without drawing them),
// or mpv would wait 0.2 s for each and fall behind the sound.
class VideoSurface : public QObject, public std::enable_shared_from_this<VideoSurface> {
    Q_OBJECT
public:
    VideoSurface();
    ~VideoSurface() override;

    struct Gpu {
        QString name;
        quint64 memory = 0;
        bool software = false;
    };

    // --- GUI thread
    void start(mpv_handle* mpv);
    void attach(VideoItem* item, QQuickWindow* window);
    void detach(VideoItem* item);
    bool ready() const { return m_ready; }
    bool shown() const { return m_mode != Hidden; }
    Gpu gpu() const { return m_gpu; }
    void setMediaOpen(bool open);
    void setFilmRect(const QRect& pixels) { std::lock_guard l(m_captureLock); m_filmRect = pixels; }
    QRect filmRect() const { std::lock_guard l(m_captureLock); return m_filmRect; }
    void setColorWanted(bool on) { m_colorWanted = on; }
    void setFrameSignalWanted(bool on) { m_frameSignal = on; }
    void grab(QSize max, std::function<void(QImage)> done);
    void updateMode();
    void redraw();
    // `all`: also the sizes that are not one click away; for a moment when nothing moves.
    void rehearseAgain(bool all) { if (m_mediaOpen) { m_unrehearsed = all ? 99 : 2; redraw(); } }
    // mpv is about to end: gives everything back, also while the window is still drawing.
    void shutdown();
    quint64 drawn() const { return m_drawn; } // film frames that reached the texture
    // Totals since the start, for tests and measurements.
    struct Meter { std::atomic<qint64> cpuUs{0}, gpuUs{0}, gpuFrames{0}, worstUs{0}, resizes{0}, resizeUs{0}, worstResizeUs{0}; } meter;
    int renderMicros() const { return m_renderUs; }
    int gpuMicros() const { return m_gpuUs; }
    QSize pixelSize() const { std::lock_guard l(m_captureLock); return m_pixels; }

    // --- render thread
    void setNode(FilmNode* node) { m_node = node; }
    void setSizesToCome(std::vector<QSize> pixels) { std::lock_guard l(m_render); m_coming = std::move(pixels); }
    FilmNode* node() const { return m_node; }
    FilmTexture* texture() const { return m_texture.get(); }
    void ensureContext(QQuickWindow* window);
    bool drawForScene(QSize size, QQuickWindow* window); // from the node, inside a frame; true if the picture changed

signals: // GUI thread
    void readyChanged(bool ready);
    void frameDrawn();
    void colorSampled(const QImage& small);

protected:
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    enum Mode { Hidden, Gui, Direct };
    class Job;
    struct Gpu3d; // Direct3D odds and ends
    struct Request { QSize max; std::function<void(QImage)> done; };

    void wake();       // any thread
    void guiWake();    // GUI thread
    void renderJob();  // render thread
    bool draw(bool force);
    void rehearse(int count);
    void skip();
    void createContext();
    void releaseContext(); // render thread, or the GUI thread when no render thread is left
    void capture();
    void finishCaptures(bool wait);
    void post(std::function<void()> f);
    void addOther(QObject* window);

    std::atomic<mpv_handle*> m_mpv{nullptr}; // null before start() and after shutdown()

    std::mutex m_render; // every mpv_render_* call: mpv allows one at a time
    mpv_render_context* m_ctx = nullptr;
    QQuickWindow* m_ctxWindow = nullptr; // whose device it draws on
    std::unique_ptr<Gpu3d> m_3d;
    std::unique_ptr<FilmTexture> m_texture;
    std::vector<QSize> m_coming; // sizes the film may be shown at next, the likeliest first
    FilmNode* m_node = nullptr;

    std::mutex m_wake; // m_window and m_mode as seen by mpv's threads
    QQuickWindow* m_window = nullptr;
    std::atomic<int> m_mode{Hidden};
    std::atomic<bool> m_queued{false};
    std::atomic<bool> m_force{false}, m_mediaOpen{false}, m_firstPicture{false}, m_needContext{false}, m_threaded{false};
    std::atomic<bool> m_swapPending{false}, m_colorWanted{false}, m_frameSignal{false};
    std::atomic<quint64> m_drawn{0};
    std::atomic<int> m_unrehearsed{0}; // how many of m_coming still have to be made ready
    std::atomic<int> m_renderUs{0}, m_gpuUs{0};
    QPointer<VideoItem> m_item;
    QSet<QObject*> m_others; // other Quick windows
    bool m_ready = false;
    Gpu m_gpu;

    mutable std::mutex m_captureLock;
    QRect m_filmRect;
    QSize m_pixels;
    std::vector<Request> m_requests;
    qint64 m_lastColor = 0;
};
