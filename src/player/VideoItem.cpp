#include "VideoItem.h"

#include <QMetaMethod>
#include <QQuickWindow>
#include <QRunnable>
#include <private/qquickitem_p.h>
#include <private/qquickwindow_p.h>

#include "FilmNode.h"
#include "MpvPlayer.h"
#include "PlayerPrivate.h"

FilmNode::FilmNode(std::shared_ptr<VideoSurface> surface, QQuickWindow* window)
    : m_surface(std::move(surface)), m_window(window) {
    setFlag(UsePreprocess);
    m_picture.setFlag(OwnedByParent, false);
    m_picture.setFiltering(QSGTexture::Linear);
    m_surface->setNode(this);
}

FilmNode::~FilmNode() {
    if (m_surface->node() == this) m_surface->setNode(nullptr);
}

void FilmNode::preprocess() {
    const bool changed = m_surface->drawForScene(m_pixels, m_window);
    if (FilmTexture* t = m_surface->texture()) {
        if (m_shown) {
            m_picture.setTexture(t);
            m_picture.setRect(m_rect);
            m_picture.markDirty(DirtyMaterial);
        }
        // Whoever blurs or samples the film works only when there is something new.
        if (provider && (changed || t->rhiTexture() != m_told)) {
            m_told = t->rhiTexture();
            emit provider->textureChanged();
        }
    }
}

void FilmNode::place(const QRectF& rect, QSize pixels, bool show) {
    m_rect = rect;
    m_pixels = pixels;
    FilmTexture* t = m_surface->texture();
    show = show && t;
    if (show) {
        m_picture.setTexture(t);
        m_picture.setRect(rect);
    }
    if (show != m_shown) {
        if (show) appendChildNode(&m_picture);
        else removeChildNode(&m_picture);
        m_shown = show;
    }
    // Makes the renderer visit this node even when nothing else changed.
    markDirty(DirtyMaterial);
    if (m_shown) m_picture.markDirty(DirtyMaterial);
}

bool FilmNode::pictureChanged() {
    if (m_shown) m_picture.markDirty(DirtyMaterial);
    if (provider) emit provider->textureChanged();
    return m_shown || provider;
}

void FilmNode::dropPicture() {
    if (m_shown) removeChildNode(&m_picture);
    m_shown = false;
    m_told = nullptr;
}

struct VideoItem::Private {
    std::shared_ptr<VideoSurface> surface;
    mutable QPointer<FilmProvider> provider;
    bool showing = false;
    QSize pixels; // what mpv draws
};

VideoItem::VideoItem(QQuickItem* parent) : QQuickItem(parent), d(new Private) {
    setFlag(ItemHasContents);
    MpvPlayer* player = MpvPlayer::instance();
    d->surface = player->d->surface;
    connect(d->surface.get(), &VideoSurface::frameDrawn, this, [this] {
        emit frameDrawn();
        MpvPlayer::instance()->d->updatePictureShown();
    });
    connect(player, &MpvPlayer::pictureShownChanged, this, [this] {
        const bool on = MpvPlayer::instance()->pictureShown();
        if (on == d->showing) return;
        d->showing = on;
        update();
        emit showingChanged();
    });
    d->showing = player->pictureShown();
    m_settled.setSingleShot(true);
    m_settled.setInterval(500);
    connect(&m_settled, &QTimer::timeout, this, [this] {
        if (!m_sizesToCome.isEmpty()) d->surface->rehearseAgain(!MpvPlayer::instance()->playingNow());
    });
    connect(player, &MpvPlayer::playingChanged, this, [this] { if (!MpvPlayer::instance()->playingNow()) m_settled.start(); });
    // Created with a parent, the item is in its window before itemChange can reach this class.
    if (window()) d->surface->attach(this, window());
}

VideoItem::~VideoItem() { d->surface->detach(this); }

bool VideoItem::showing() const { return d->showing; }

QSGTextureProvider* VideoItem::textureProvider() const {
    // Asked for on the render thread while the GUI thread waits.
    if (!d->provider) {
        d->provider = new FilmProvider(d->surface);
        if (d->surface->node()) d->surface->node()->provider = d->provider;
    }
    return d->provider;
}

QSGNode* VideoItem::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* node = static_cast<FilmNode*>(old);
    if (!node) node = new FilmNode(d->surface, window());
    node->provider = d->provider;
    d->surface->ensureContext(window());
    d->surface->setFrameSignalWanted(m_wantFrames);
    // Snap to whole screen pixels: at 125 % or 150 % scaling an item may start in the middle of
    // one, and stretching the film by half a pixel would blur all of it.
    const qreal dpr = window()->effectiveDevicePixelRatio();
    const QRectF scene = mapRectToScene(boundingRect());
    const QRectF px(QPointF(std::round(scene.left() * dpr), std::round(scene.top() * dpr)),
                    QPointF(std::round(scene.right() * dpr), std::round(scene.bottom() * dpr)));
    QRectF rect = mapRectFromScene(QRectF(px.topLeft() / dpr, px.size() / dpr));
    if (m_sliding && d->showing && d->pixels.isValid()) {
        // The film without its black bars goes to the middle of the item, as large as fits.
        QRectF film = d->surface->filmRect();
        if (film.isEmpty()) film = QRectF(QPointF(), d->pixels);
        const qreal w = rect.width() / film.width(), h = rect.height() / film.height();
        const qreal k = m_cover ? std::max(w, h) : std::min(w, h);
        rect = QRectF(rect.center() - film.center() * k, QSizeF(d->pixels) * k);
    } else {
        d->pixels = px.size().toSize().expandedTo({2, 2});
    }
    std::vector<QSize> coming;
    for (const QRectF& r : m_sizesToCome) coming.push_back((r.size() * dpr).toSize());
    d->surface->setSizesToCome(std::move(coming));
    node->place(rect, d->pixels, d->showing);
    return node;
}

void VideoItem::itemChange(ItemChange c, const ItemChangeData& v) {
    if (c == ItemSceneChange) {
        if (v.window) d->surface->attach(this, v.window);
        else d->surface->detach(this);
    } else if (c == ItemVisibleHasChanged) {
        d->surface->updateMode();
    } else if (c == ItemDevicePixelRatioHasChanged) {
        update();
    }
    QQuickItem::itemChange(c, v);
}

void VideoItem::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    update();
}

void VideoItem::releaseResources() {
    if (!d->provider) return;
    struct Cleanup : QRunnable {
        QPointer<FilmProvider> p;
        void run() override { delete p; }
    };
    auto* job = new Cleanup;
    job->p = d->provider;
    d->provider = nullptr;
    if (window()) window()->scheduleRenderJob(job, QQuickWindow::BeforeSynchronizingStage);
}
