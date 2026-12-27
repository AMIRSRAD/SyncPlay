#pragma once

#include <QPointer>
#include <QQuickItem>
#include <QSGTextureProvider>
#include <QtQml/qqmlregistration.h>

class BackdropProvider;

// The blurred picture behind every glass panel: `source` (the film or the home picture) at 1/8
// size, blurred on the graphics card. Shaders use this item as their texture.
//
// One item instead of a chain of layered ShaderEffects, because a layer reports its change to the
// next one through a new window update: three layers turned 24 film pictures a second into 150
// redraws. Here all passes are recorded in the frame that shows the picture, and none if nothing
// changed.
class Backdrop : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickItem* source READ source WRITE setSource NOTIFY sourceChanged)

public:
    explicit Backdrop(QQuickItem* parent = nullptr);
    ~Backdrop() override;
    QQuickItem* source() const { return m_source; }
    void setSource(QQuickItem* source);
    bool isTextureProvider() const override { return true; }
    QSGTextureProvider* textureProvider() const override;

signals:
    void sourceChanged();

protected:
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;
    void releaseResources() override;

private slots:
    void invalidateSceneGraph(); // called by Qt on the render thread

private:
    QPointer<QQuickItem> m_source;
    mutable BackdropProvider* m_provider = nullptr;
};
