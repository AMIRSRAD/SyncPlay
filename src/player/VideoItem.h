#pragma once

#include <QMetaMethod>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>

// Shows the film. mpv (gpu-next) draws on Qt's Direct3D device into a texture that the
// scene graph uses directly, so frames never pass through the CPU.
// It is a texture provider: the glass shaders sample it.
class VideoItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    // True once a frame of the current film has been drawn.
    Q_PROPERTY(bool showing READ showing NOTIFY showingChanged)

public:
    explicit VideoItem(QQuickItem* parent = nullptr);
    ~VideoItem() override;
    bool showing() const;
    bool isTextureProvider() const override { return true; }
    QSGTextureProvider* textureProvider() const override;

signals:
    void showingChanged();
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
    bool m_wantFrames = false;
    struct Private;
    std::unique_ptr<Private> d;
};
