#include <QCoreApplication>
#include <QGuiApplication>

#include <cmath>

#include "PlayerPrivate.h"
#include "Settings.h"
#include "core/net_proxy.h"

// Settings take effect at once: each one is written to mpv when it changes.

template <class Signal, class F>
static void bind(MpvPlayer::Private* d, Signal signal, F apply) {
    QObject::connect(Settings::instance(), signal, d, apply);
}

void MpvPlayer::Private::bindSettings() {
    Settings* s = Settings::instance();
    const auto volume = [this, s] { set("volume", std::clamp(s->volume(), 0.0, 130.0)); };
    volume();
    bind(this, &Settings::volumeChanged, [this, s, volume] { volume(); emit q->osd(tr("Volume %1").arg(qRound(s->volume()))); });
    set("mute", s->muted());
    bind(this, &Settings::mutedChanged, [this, s] {
        set("mute", s->muted());
        emit q->osd(s->muted() ? tr("Muted") : tr("Volume %1").arg(qRound(s->volume())));
    });
    q->setSpeed(s->speed());
    bind(this, &Settings::speedChanged, [this, s] { q->setSpeed(s->speed()); });

    // Decodes on Qt's own graphics device, so the picture never leaves the graphics card. Films
    // the card cannot decode fall back to the processor by themselves.
    const auto decoder = [this, s] { set("hwdec", s->hardwareDecoding() ? "auto-safe" : "no"); };
    decoder();
    bind(this, &Settings::hardwareDecodingChanged, decoder);

    const auto number = [this](const char* name, auto getter, auto signal) {
        set(name, (Settings::instance()->*getter)());
        bind(this, signal, [this, name, getter] { set(name, (Settings::instance()->*getter)()); });
    };
    number("brightness", &Settings::brightness, &Settings::brightnessChanged);
    number("contrast", &Settings::contrast, &Settings::contrastChanged);
    number("saturation", &Settings::saturation, &Settings::saturationChanged);
    number("gamma", &Settings::gamma, &Settings::gammaChanged);
    number("hue", &Settings::hue, &Settings::hueChanged);

    const auto tone = [this, s] {
        static const QStringList known{"auto", "clip", "linear", "gamma", "reinhard", "hable", "mobius", "bt.2390", "spline", "bt.2446a", "st2094-40", "st2094-10"};
        const QString t = s->toneMapping().toLower();
        set("tone-mapping", known.contains(t) ? t : QStringLiteral("auto"));
        // 0 = the curve's own value; each curve means something else by the number.
        set("tone-mapping-param", s->toneMappingParam() > 0 ? QVariant(s->toneMappingParam()) : QVariant(QStringLiteral("default")));
        set("target-peak", s->targetPeak() >= 10 ? QVariant(qRound(s->targetPeak())) : QVariant(QStringLiteral("auto")));
    };
    tone();
    bind(this, &Settings::toneMappingChanged, tone);
    bind(this, &Settings::toneMappingParamChanged, tone);
    bind(this, &Settings::targetPeakChanged, tone);

    const auto style = [this] { applySubtitles(); };
    style();
    bind(this, &Settings::subFontChanged, style);
    bind(this, &Settings::subSizeChanged, style);
    bind(this, &Settings::subColorChanged, style);
    bind(this, &Settings::subOpacityChanged, style);
    bind(this, &Settings::subBorderChanged, style);
    bind(this, &Settings::subShadowChanged, style);
    bind(this, &Settings::subSpacingChanged, style);
    bind(this, &Settings::subPositionChanged, style);
    bind(this, &Settings::subMarginXChanged, style);
    bind(this, &Settings::subMarginYChanged, style);
    bind(this, &Settings::subAlignXChanged, style);
    bind(this, &Settings::subAlignYChanged, style);
    bind(this, &Settings::subBoldChanged, style);
    bind(this, &Settings::subItalicChanged, style);
    bind(this, &Settings::subOverrideStyleChanged, style);
    set("sub-visibility", s->subtitlesOn());
    bind(this, &Settings::subtitlesOnChanged, [this, s] {
        set("sub-visibility", s->subtitlesOn());
        // Switched on, but the film had none chosen: take the first.
        if (s->subtitlesOn()) {
            int first = 0;
            bool any = false;
            for (const QVariant& v : raw.tracks) {
                const QVariantMap t = v.toMap();
                if (t["type"] != QLatin1String("sub")) continue;
                if (!first) first = t["id"].toInt();
                any = any || t["selected"].toBool();
            }
            if (!any && first) set("sid", first);
        }
        emit q->tracksChanged();
    });

    applyAudioDevice();
    bind(this, &Settings::audioDeviceChanged, [this] { applyAudioDevice(); });
    // Quiet talk louder, loud scenes softer, slowly enough not to pump.
    const auto normaliser = [this, s](bool start) {
        if (s->normalizeAudio()) command({"af", "add", "@even:lavfi=[dynaudnorm=f=250:g=15:p=0.9:m=6:s=8]"});
        else if (!start) command({"af", "remove", "@even"});
    };
    normaliser(true);
    bind(this, &Settings::normalizeAudioChanged, [normaliser] { normaliser(false); });

    applyShaders();
    bind(this, &Settings::shadersChanged, [this] { applyShaders(); });
    applyStreamQuality(false);
    bind(this, &Settings::streamQualityChanged, [this] { bestCap = tooMuch = 0; applyStreamQuality(true); });
    applyProxy();
    bind(this, &Settings::useSystemProxyChanged, [this] { applyProxy(); });
    bind(this, &Settings::repeatModeChanged, [this] { emit q->playlistChanged(); });
    bind(this, &Settings::videoQualityChanged, [this] { qualityCap = 2; quality = -1; applyQuality(); });

    duckTimer.setInterval(16);
    connect(&duckTimer, &QTimer::timeout, this, [this] {
        // Down fast, back slowly, like a sound engineer's hand.
        duckNow += (duck - duckNow) * (duck < duckNow ? 0.22 : 0.06);
        if (std::abs(duckNow - duck) < 0.004) { duckNow = duck; duckTimer.stop(); }
        set("volume-gain", duckNow >= 0.999 ? 0.0 : std::max(-60.0, 20 * std::log10(std::max(duckNow, 0.001))));
    });
}

void MpvPlayer::setDuck(double factor) {
    factor = std::isfinite(factor) ? std::clamp(factor, 0.0, 1.0) : 1.0;
    if (factor == d->duck) return;
    d->duck = factor;
    d->duckTimer.start();
}

void MpvPlayer::Private::applySubtitles() {
    const Settings* s = Settings::instance();
    static const char* const across[]{"left", "center", "right"};
    static const char* const down[]{"top", "center", "bottom"};
    QColor c = s->subColor().isValid() ? s->subColor() : QColor(Qt::white);
    c.setAlphaF(float(std::clamp(s->subOpacity(), 0.0, 1.0)));
    QColor edge(0, 0, 0, c.alpha()), shade(0, 0, 0, qRound(c.alpha() * 0.6));
    set("sub-font", s->subFont().isEmpty() ? QStringLiteral("Segoe UI") : s->subFont());
    set("sub-font-size", s->subSize());
    set("sub-color", c.name(QColor::HexArgb));
    // Otherwise see-through letters would sit in a solid black outline.
    set("sub-outline-color", edge.name(QColor::HexArgb));
    set("sub-shadow-color", shade.name(QColor::HexArgb));
    set("sub-outline-size", s->subBorder());
    set("sub-shadow-offset", s->subShadow());
    set("sub-spacing", std::clamp(s->subSpacing(), -10.0, 10.0));
    placeSubtitles();
    set("sub-margin-x", std::max(0, 19 + qRound(s->subMarginX())));
    set("sub-margin-y", std::max(0, 34 + qRound(s->subMarginY())));
    set("sub-align-x", across[std::clamp(s->subAlignX(), 0, 2)]);
    set("sub-align-y", down[std::clamp(s->subAlignY(), 0, 2)]);
    set("sub-bold", s->subBold());
    set("sub-italic", s->subItalic());
    set("sub-ass-override", s->subOverrideStyle() ? "force" : "scale");
}

void MpvPlayer::Private::applyShaders() {
    command({"change-list", "glsl-shaders", "clr", ""});
    for (const QString& f : Settings::instance()->shaders()) command({"change-list", "glsl-shaders", "append", f});
}

void MpvPlayer::Private::applyAudioDevice() {
    // When the only device goes away mpv plays into nothing, and stays there when it is back.
    if (!Settings::testMode() && raw.devices.size() > 1)
        get("current-ao", [this](int error, const QVariant& ao) { if (error >= 0 && ao.toString() == QLatin1String("null")) command({"ao-reload"}); });
    const QString wanted = Settings::instance()->audioDevice();
    // The chosen device may be unplugged. Play on the default one meanwhile; the choice stays
    // and takes effect again when the device comes back.
    bool there = false;
    for (const QVariant& v : raw.devices) there = there || v.toMap()["name"] == wanted;
    const QString use = there && !wanted.isEmpty() ? wanted : QStringLiteral("auto");
    if (statValues.value(QStringLiteral("device")) == use) return;
    statValues[QStringLiteral("device")] = use;
    set("audio-device", use);
}

void MpvPlayer::Private::applyProxy() {
    proxy = Settings::instance()->useSystemProxy() ? QString::fromStdString(DetectSystemProxy()) : QString();
    set("http-proxy", proxy);
}
