#include <QCoreApplication>

#include <algorithm>
#include <cmath>

#include "App.h"
#include "PlayerPrivate.h"
#include "Settings.h"

// How carefully the picture is scaled, the colour of the picture, and the numbers for
// "playback details".

void MpvPlayer::Private::applyQuality() {
    const QString wish = Settings::instance()->videoQuality();
    int level = 1;
    if (wish == QLatin1String("high")) level = 2;
    else if (wish == QLatin1String("fast")) level = 0;
    else {
        const auto gpu = surface->gpu();
        const double load = double(raw.video["w"].toInt()) * raw.video["h"].toInt() * std::max(24.0, raw.fps);
        const double uhd30 = 3840.0 * 2160 * 31;
        if (gpu.software) level = 0;
        else if (gpu.memory >= (quint64(1800) << 20)) level = load > uhd30 * 2.2 ? 1 : 2; // a card of its own
        else level = load > uhd30 ? 0 : 1;                                               // part of the processor
        level = std::min(level, qualityCap);
    }
    if (level == quality) return;
    quality = level;
    static constexpr struct { const char* name; const char* fast; const char* normal; const char* high; } k[]{
        {"scale", "bilinear", "lanczos", "ewa_lanczossharp"},
        {"cscale", "bilinear", "", ""},
        {"dscale", "bilinear", "hermite", "hermite"},
        {"scale-antiring", "0", "0.4", "0.6"},
        {"correct-downscaling", "no", "yes", "yes"},
        {"linear-downscaling", "no", "yes", "yes"},
        {"sigmoid-upscaling", "no", "yes", "yes"},
        {"deband", "no", "no", "yes"},
        {"deband-iterations", "1", "1", "1"},
        {"deband-threshold", "32", "32", "32"},
        {"deband-grain", "0", "0", "8"},
        {"hdr-compute-peak", "no", "auto", "yes"},
        {"hdr-peak-percentile", "0", "99.995", "99.995"},
        {"hdr-contrast-recovery", "0", "0", "0.3"},
        {"dither", "ordered", "fruit", "fruit"},
    };
    for (const auto& o : k) set(o.name, level == 0 ? o.fast : level == 1 ? o.normal : o.high);
    qCInfo(lcPlayer) << "picture quality level" << level;
}

void MpvPlayer::Private::onSecond() {
    if (!hasMedia) { second.stop(); return; }
    // Nobody pays for the colour unless something is tinted with it.
    surface->setColorWanted(q->colorWanted());

    if (playing && shown && surface->shown() && film.moving && !seeking.active && !raw.pausedForCache)
        get("frame-drop-count", [this, no = filmNo](int e, const QVariant& v) {
            if (e < 0 || no != filmNo) return;
            const qint64 total = v.toLongLong(), now = total - drops;
            const bool counted = dropsAt == qint64(no);
            drops = total;
            dropsAt = qint64(no);
            statValues[QStringLiteral("dropped")] = total;
            if (counted) judgeFrames(now);
        });
    if (statsOn) updateStats();
    if (!playing && !statsOn) second.stop();
}

void MpvPlayer::Private::judgeFrames(qint64 dropped) {
    const auto* settings = Settings::instance();
    if (settings->videoQuality() == QLatin1String("auto")) {
        // Two bad seconds in a row are the graphics card, not a passing hiccup.
        const double frame = 1e6 / std::max(1.0, raw.fps * speed);
        const bool slow = dropped > std::max(2.0, raw.fps * 0.05) || surface->gpuMicros() > frame * 0.7 ||
                          surface->renderMicros() > 9000; // holds up the rest of the window
        slowSeconds = slow ? slowSeconds + 1 : 0;
        if (slowSeconds >= 2 && quality > 0) {
            qualityCap = quality - 1;
            slowSeconds = 0;
            applyQuality();
        }
    }
    // "Best" follows the screen, which can be more than this PC decodes in time. Only when the
    // film waits on this side and not on the network, and only once: the cap stays.
    const bool fed = raw.cacheTime - clock.value() > 5 || (film.duration > 0 && raw.cacheTime > film.duration - 2);
    const int lines = std::min(raw.video["w"].toInt(), raw.video["h"].toInt());
    if (!film.page || bestCap || settings->streamQuality() != QLatin1String("best") || lines <= 1100 || !fed || recovering()) return;
    tooMuch = dropped > std::max(3.0, raw.fps * 0.1) ? tooMuch + 1 : std::max(0, tooMuch - 2);
    if (tooMuch < 10) return;
    tooMuch = 0;
    bestCap = 1080;
    App::instance()->toast(tr("This PC cannot keep up with this stream in full size, so it now plays in 1080p."));
    applyStreamQuality(true);
}

void MpvPlayer::Private::onColor(const QImage& small) {
    const QColor c = PlayerUtil::livelyColor(small);
    if (!c.isValid() || !shown) return; // grey scenes keep the last colour
    const auto apart = [&](int a, int b) { return std::abs(a - b) > 3; };
    if (color.isValid() && !apart(c.red(), color.red()) && !apart(c.green(), color.green()) && !apart(c.blue(), color.blue())) return;
    color = c;
    emit q->pictureColorChanged();
}

QColor MpvPlayer::pictureColor() const { return d->color; }

bool MpvPlayer::statsOn() const { return d->statsOn; }
void MpvPlayer::setStatsOn(bool on) {
    if (on == d->statsOn) return;
    d->statsOn = on;
    if (on && d->hasMedia) { d->second.start(); d->updateStats(); }
    emit statsChanged();
}
QVariantList MpvPlayer::stats() const { return d->stats; }

void MpvPlayer::Private::updateStats() {
    static const char* const names[]{"hwdec-current", "video-codec", "estimated-vf-fps", "video-bitrate", "audio-codec-name", "audio-params",
                                     "audio-bitrate", "avsync", "frame-drop-count", "decoder-frame-drop-count", "demuxer-cache-duration",
                                     "cache-speed", "current-ao", "video-out-params"};
    for (const char* n : names)
        get(n, [this, n](int e, const QVariant& v) {
            statValues[QLatin1String(n)] = e < 0 ? QVariant() : v;
            if (n != names[std::size(names) - 1] || !statsOn) return;
            const auto& s = statValues;
            QVariantList out;
            const auto line = [&out](const QString& name, const QString& value) { if (!value.isEmpty()) out << QVariantMap{{"name", name}, {"value", value}}; };
            const auto rate = [](double bits) { return bits <= 0 ? QString() : bits >= 1e6 ? tr("%1 Mbit/s").arg(bits / 1e6, 0, 'f', 1) : tr("%1 kbit/s").arg(qRound(bits / 1e3)); };
            const QVariantMap a = s["audio-params"].toMap();
            const QString hw = s["hwdec-current"].toString();
            const bool shownNow = film.moving;
            if (shownNow) {
                line(tr("Film"), QStringLiteral("%1 × %2, %3").arg(raw.video["w"].toInt()).arg(raw.video["h"].toInt()).arg(film.info));
                line(tr("Shown at"), QStringLiteral("%1 × %2").arg(surface->pixelSize().width()).arg(surface->pixelSize().height()));
                line(tr("Decoded by"), hw.isEmpty() || hw == QLatin1String("no") ? tr("Processor") : tr("Graphics card (%1)").arg(hw));
                line(tr("Graphics card"), surface->gpu().name);
                const double fps = s["estimated-vf-fps"].toDouble();
                line(tr("Frame rate"), fps > 0 ? tr("%1 fps").arg(fps, 0, 'f', 2) : QString());
                line(tr("Dropped frames"), QString::number(s["frame-drop-count"].toLongLong() + s["decoder-frame-drop-count"].toLongLong()));
                line(tr("Drawing"), tr("%1 ms processor, %2 ms graphics card").arg(surface->renderMicros() / 1000.0, 0, 'f', 2).arg(surface->gpuMicros() / 1000.0, 0, 'f', 2));
                line(tr("Picture quality"), quality == 2 ? tr("High") : quality == 1 ? tr("Balanced") : tr("Fast"));
                line(tr("Video data"), rate(s["video-bitrate"].toDouble()));
            }
            if (!a.isEmpty())
                line(tr("Sound"), QStringLiteral("%1, %2, %3 kHz").arg(PlayerUtil::codecName(s["audio-codec-name"].toString()),
                                  PlayerUtil::channelName(a["channel-count"].toInt())).arg(a["samplerate"].toDouble() / 1000, 0, 'g', 4));
            if (shownNow && !a.isEmpty()) line(tr("Sound against picture"), tr("%1 ms").arg(qRound(s["avsync"].toDouble() * 1000)));
            if (film.stream) {
                line(tr("Loaded ahead"), tr("%1 s").arg(s["demuxer-cache-duration"].toDouble(), 0, 'f', 1));
                line(tr("Download"), rate(s["cache-speed"].toDouble() * 8));
            }
            if (std::abs(speed - 1) > 0.0005) line(tr("Speed"), QStringLiteral("%1×").arg(speed, 0, 'f', 3));
            stats = out;
            emit q->statsChanged();
        });
}
