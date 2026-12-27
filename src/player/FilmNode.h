#pragma once

#include <QSGSimpleTextureNode>
#include <QSGTextureProvider>

#include "VideoSurface.h"

class QQuickWindow;

// What shaders that take the VideoItem as their source sample. Lives on the render thread.
class FilmProvider : public QSGTextureProvider {
    Q_OBJECT
public:
    explicit FilmProvider(std::shared_ptr<VideoSurface> s) : m_surface(std::move(s)) {}
    QSGTexture* texture() const override { return m_surface->texture(); }

private:
    std::shared_ptr<VideoSurface> m_surface;
};

// Draws the film into its texture just before the scene is rendered. The picture node hangs
// below it only while there is something to show.
class FilmNode : public QSGNode {
public:
    FilmNode(std::shared_ptr<VideoSurface> surface, QQuickWindow* window);
    ~FilmNode() override;
    void preprocess() override;
    void place(const QRectF& rect, QSize pixels, bool show);
    bool pictureChanged(); // render thread, between frames; true if the window must repaint
    bool pictureShown() const { return m_shown; }
    void dropPicture();    // the texture is about to go while the scene stays
    QPointer<FilmProvider> provider;

private:
    std::shared_ptr<VideoSurface> m_surface;
    QQuickWindow* m_window;
    QSGSimpleTextureNode m_picture;
    QSize m_pixels{2, 2};
    QRectF m_rect;
    bool m_shown = false;
    const void* m_told = nullptr; // texture that provider's listeners know; compared only
};
