// Demo film: one still picture, drawn like a real frame.
#include "VideoItem.h"

#include <QImage>
#include <QPainter>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>
#include <QSvgRenderer>

namespace { struct Provider : QSGTextureProvider { QSGTexture* t = nullptr; QSGTexture* texture() const override { return t; } }; }
struct VideoItem::Private { mutable Provider* provider = nullptr; QSize size; };
VideoItem::VideoItem(QQuickItem* parent) : QQuickItem(parent), d(new Private) { setFlag(ItemHasContents); }
VideoItem::~VideoItem() = default;
bool VideoItem::showing() const { return true; }
QSGTextureProvider* VideoItem::textureProvider() const { if (!d->provider) d->provider = new Provider; return d->provider; }
QSGNode* VideoItem::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* n = static_cast<QSGSimpleTextureNode*>(old);
    if (!n) { n = new QSGSimpleTextureNode; n->setOwnsTexture(true); n->setFiltering(QSGTexture::Linear); }
    const QSize s = (size() * window()->effectiveDevicePixelRatio()).toSize().expandedTo({2, 2});
    if (s != d->size) {
        d->size = s;
        QImage img(s, QImage::Format_RGB32); img.fill(Qt::black);
        QSvgRenderer svg(QStringLiteral(SYNCPLAY_SOURCE_DIR "/tests/ui_demo/art/scene.svg"));
        QPainter p(&img); p.setRenderHint(QPainter::Antialiasing);
        const double k = std::max(s.width() / 1440.0, s.height() / 900.0); const QSizeF f(1440 * k, 900 * k);
        svg.render(&p, QRectF((s.width() - f.width()) / 2, (s.height() - f.height()) / 2, f.width(), f.height())); p.end();
        QSGTexture* t = window()->createTextureFromImage(img); n->setTexture(t);
        static_cast<Provider*>(textureProvider())->t = t; emit d->provider->textureChanged();
    }
    n->setRect(boundingRect());
    return n;
}
void VideoItem::itemChange(ItemChange c, const ItemChangeData& v) { QQuickItem::itemChange(c, v); }
void VideoItem::geometryChange(const QRectF& a, const QRectF& b) { QQuickItem::geometryChange(a, b); update(); }
void VideoItem::releaseResources() {}
