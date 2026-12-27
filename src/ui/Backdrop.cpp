#include "Backdrop.h"

#include <QFile>
#include <QQuickWindow>
#include <QRunnable>
#include <QSGNode>
#include <QSGTexture>
#include <cmath>
#include <private/qquickwindow_p.h>
#include <private/qsgdefaultrendercontext_p.h>
#include <rhi/qrhi.h>

namespace {
QShader shader(const char* name) {
    QFile f(QStringLiteral(":/qml/shaders/%1.qsb").arg(QLatin1String(name)));
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

// Our result, as the scene graph wants to see it. The pixels belong to BackdropNode.
class Result : public QSGTexture {
public:
    QRhiTexture* rhi = nullptr;
    Result() { setFiltering(Linear); setHorizontalWrapMode(ClampToEdge); setVerticalWrapMode(ClampToEdge); }
    qint64 comparisonKey() const override { return qint64(rhi); }
    QRhiTexture* rhiTexture() const override { return rhi; }
    QSize textureSize() const override { return rhi ? rhi->pixelSize() : QSize(); }
    bool hasAlphaChannel() const override { return false; }
    bool hasMipmaps() const override { return false; }
};
} // namespace

class BackdropProvider : public QSGTextureProvider {
public:
    Result result;
    QSGTexture* texture() const override { return result.rhi ? const_cast<Result*>(&result) : nullptr; }
};

// Lives on the render thread. Draws nothing itself; preprocess() runs once per window frame,
// before the scene is drawn.
class BackdropNode : public QSGNode {
public:
    BackdropNode(QQuickWindow* w, BackdropProvider* p) : m_window(w), m_out(p) {
        setFlag(UsePreprocess);
        QObject::connect(w, &QQuickWindow::afterFrameEnd, &m_context, [this] { m_done = false; }, Qt::DirectConnection);
    }
    ~BackdropNode() override {
        if (m_out) m_out->result.rhi = nullptr;
    }

    void setSource(QSGTextureProvider* source, QSize size) {
        if (m_source != source) {
            QObject::disconnect(m_changed);
            m_source = source;
            if (source)
                m_changed = QObject::connect(source, &QSGTextureProvider::textureChanged, &m_context, [this] {
                    m_dirty = true;
                    // The film may be drawn after our passes were recorded. That is fine: they run
                    // when the frame ends and see it. Only a new texture object needs another frame.
                    const QSGTexture* t = m_done && m_source ? m_source->texture() : nullptr;
                    if (t && idOf(t->rhiTexture()) != m_input) m_window->update();
                }, Qt::DirectConnection);
            m_dirty = true;
        }
        if (m_size != size) { m_size = size; m_dirty = true; }
    }

    void preprocess() override {
        m_done = true;
        QSGTexture* in = m_source ? m_source->texture() : nullptr;
        if (!in) return;
        // A layered item is drawn on demand, by whoever needs it first in a frame.
        if (auto* layer = qobject_cast<QSGDynamicTexture*>(in); layer && layer->updateTexture()) m_dirty = true;
        QRhi* rhi = m_window->rhi();
        auto* context = static_cast<QSGDefaultRenderContext*>(QQuickWindowPrivate::get(m_window)->context);
        QRhiCommandBuffer* cb = context->currentFrameCommandBuffer();
        QRhiTexture* texture = in->rhiTexture();
        if (!rhi || !cb) return;
        QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
        in->commitTextureOperations(rhi, batch); // pictures from files are uploaded late
        if (!texture) texture = in->rhiTexture();
        if (!texture || (!m_dirty && idOf(texture) == m_input)) { cb->resourceUpdate(batch); return; }
        if (!prepare(rhi, texture)) { cb->resourceUpdate(batch); return; }
        m_dirty = false;

        const float w = 1.f / m_size.width(), h = 1.f / m_size.height();
        const float steps[3][4] = {{w, h, 0, 0}, {w, 0, 0, 0}, {0, h, 0, 0}};
        for (int i = 0; i < 3; ++i) batch->updateDynamicBuffer(m_pass[i].uniforms.get(), 0, 16, steps[i]);
        for (Pass& p : m_pass) {
            cb->beginPass(p.target.get(), Qt::black, {1.f, 0}, batch);
            batch = nullptr;
            cb->setGraphicsPipeline(p.pipeline.get());
            cb->setViewport({0, 0, float(m_size.width()), float(m_size.height())});
            cb->setShaderResources(p.bindings.get());
            cb->draw(3);
            cb->endPass();
        }
    }

private:
    struct Pass {
        std::unique_ptr<QRhiTexture> texture;
        std::unique_ptr<QRhiTextureRenderTarget> target;
        std::unique_ptr<QRhiRenderPassDescriptor> descriptor;
        std::unique_ptr<QRhiBuffer> uniforms;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        std::unique_ptr<QRhiGraphicsPipeline> pipeline;
    };

    static quint64 idOf(const QRhiTexture* t) { return t ? t->globalResourceId() : 0; }

    // Shrink, blur sideways, blur up and down. Only the first pass depends on the source texture.
    bool prepare(QRhi* rhi, QRhiTexture* input) {
        if (m_failed) return false;
        const bool resized = !m_pass[0].texture || m_pass[0].texture->pixelSize() != m_size;
        if (!resized && idOf(input) == m_input) return true;
        if (!m_sampler) {
            m_sampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                            QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
            m_failed = !m_sampler->create();
        }
        // Ten bits a colour: large soft gradients show steps with eight.
        const auto format = rhi->isTextureFormatSupported(QRhiTexture::RGB10A2, QRhiTexture::RenderTarget)
                                ? QRhiTexture::RGB10A2 : QRhiTexture::RGBA8;
        for (int i = 0; i < 3 && !m_failed; ++i) {
            Pass& p = m_pass[i];
            if (resized) {
                p.pipeline.reset(); p.target.reset(); p.descriptor.reset();
                if (p.texture) p.texture.release()->deleteLater(); // glass drawn this frame may still use it
                p.texture.reset(rhi->newTexture(format, m_size, 1, QRhiTexture::RenderTarget));
                m_failed |= !p.texture->create();
                p.target.reset(rhi->newTextureRenderTarget({QRhiColorAttachment(p.texture.get())}));
                p.descriptor.reset(p.target->newCompatibleRenderPassDescriptor());
                p.target->setRenderPassDescriptor(p.descriptor.get());
                m_failed |= !p.target->create();
                if (!p.uniforms) {
                    p.uniforms.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 16));
                    m_failed |= !p.uniforms->create();
                }
            } else if (i > 0) {
                break;
            }
            p.bindings.reset(rhi->newShaderResourceBindings());
            p.bindings->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage, p.uniforms.get()),
                QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                          i ? m_pass[i - 1].texture.get() : input, m_sampler.get())});
            m_failed |= !p.bindings->create();
            if (!p.pipeline) {
                p.pipeline.reset(rhi->newGraphicsPipeline());
                p.pipeline->setShaderStages({{QRhiShaderStage::Vertex, shader("backdrop.vert")},
                                             {QRhiShaderStage::Fragment, shader(i ? "backdrop_blur.frag" : "backdrop_down.frag")}});
                p.pipeline->setShaderResourceBindings(p.bindings.get());
                p.pipeline->setRenderPassDescriptor(p.descriptor.get());
                m_failed |= !p.pipeline->create();
            }
        }
        m_input = idOf(input);
        if (m_failed) { qWarning("The blur behind panels could not be set up"); return false; }
        if (resized && m_out) {
            m_out->result.rhi = m_pass[2].texture.get();
            emit m_out->textureChanged();
        }
        return true;
    }

    QQuickWindow* m_window;
    QPointer<BackdropProvider> m_out;
    QPointer<QSGTextureProvider> m_source;
    QObject m_context;              // ends the connections together with this node
    QMetaObject::Connection m_changed;
    quint64 m_input = 0; // id of the texture the first pass reads; an address could be used again
    QSize m_size;
    bool m_dirty = true, m_done = false, m_failed = false;
    std::unique_ptr<QRhiSampler> m_sampler;
    Pass m_pass[3];
};

Backdrop::Backdrop(QQuickItem* parent) : QQuickItem(parent) { setFlag(ItemHasContents); }

Backdrop::~Backdrop() = default; // releaseResources() has handed the provider to the render thread

void Backdrop::setSource(QQuickItem* source) {
    if (m_source == source) return;
    if (m_source) m_source->disconnect(this);
    m_source = source;
    if (source) {
        connect(source, &QQuickItem::widthChanged, this, &QQuickItem::update);
        connect(source, &QQuickItem::heightChanged, this, &QQuickItem::update);
    }
    emit sourceChanged();
    update();
}

QSGTextureProvider* Backdrop::textureProvider() const {
    if (!m_provider) m_provider = new BackdropProvider; // asked for on the render thread
    return m_provider;
}

QSGNode* Backdrop::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* node = static_cast<BackdropNode*>(old);
    if (!node) node = new BackdropNode(window(), static_cast<BackdropProvider*>(textureProvider()));
    const bool usable = m_source && m_source->isTextureProvider() && m_source->window() == window();
    const QSize size(std::max(32, int(std::ceil((usable ? m_source->width() : 0) / 8))),
                     std::max(18, int(std::ceil((usable ? m_source->height() : 0) / 8))));
    node->setSource(usable ? m_source->textureProvider() : nullptr, size);
    node->markDirty(QSGNode::DirtyMaterial);
    return node;
}

void Backdrop::invalidateSceneGraph() {
    delete m_provider;
    m_provider = nullptr;
}

void Backdrop::releaseResources() {
    if (!m_provider) return;
    struct Cleanup : QRunnable {
        BackdropProvider* provider;
        void run() override { delete provider; }
    };
    auto* job = new Cleanup;
    job->provider = m_provider;
    m_provider = nullptr;
    window()->scheduleRenderJob(job, QQuickWindow::BeforeSynchronizingStage);
}
