#pragma once

#include <QMetaMethod>
#include <QQuickItem>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

// Shows the film. mpv (gpu-next) draws on Qt's Direct3D device into a texture that the
// scene graph uses directly, so frames never pass through the CPU.
// It is a texture provider: the glass shaders sample it.
class VideoItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    // True once a frame of the current film has been drawn.
    Q_PROPERTY(bool showing READ showing NOTIFY showingChanged)

    // Sizes the film may soon be shown at (rectangles; only the size counts), see VideoSurface::rehearse.
    Q_PROPERTY(QList<QRectF> sizesToCome READ sizesToCome WRITE setSizesToCome NOTIFY sizesToComeChanged)
    // While true the picture keeps its pixels and is only scaled to the item, bars left out.
    Q_PROPERTY(bool sliding MEMBER m_sliding WRITE setSliding NOTIFY slidingChanged)
    Q_PROPERTY(bool cover MEMBER m_cover NOTIFY coverChanged) // the film fills the item and is cut, no bars

public:
    explicit VideoItem(QQuickItem* parent = nullptr);
    ~VideoItem() override;
    bool showing() const;
    QList<QRectF> sizesToCome() const { return m_sizesToCome; }
    void setSizesToCome(const QList<QRectF>& s) { if (s == m_sizesToCome) return; m_sizesToCome = s; update(); m_settled.start(); emit sizesToComeChanged(); }
    void setSliding(bool on) { if (on == m_sliding) return; m_sliding = on; update(); emit slidingChanged(); }
    bool isTextureProvider() const override { return true; }
    QSGTextureProvider* textureProvider() const override;

signals:
    void showingChanged();
    void sizesToComeChanged();
    void slidingChanged();
    void coverChanged();
    void frameDrawn(); // each new film frame, on the GUI thread

protected:
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;
    void itemChange(ItemChange, const ItemChangeData&) override;
    void geometryChange(const QRectF& now, const QRectF& before) override;
    void releaseResources() override;
    void connectNotify(const QMetaMethod& signal) override {
        // The GUI thread is woken for every frame only if somebody listens.
        if (signal == QMetaMethod::fromSignal(&VideoItem::frameDrawn)) { m_wantFrames = true; update(); }
    }

private:
    bool m_wantFrames = false, m_sliding = false, m_cover = false;
    QList<QRectF> m_sizesToCome;
    QTimer m_settled; // the window has kept its size for a moment
    struct Private;
    std::unique_ptr<Private> d;
};
