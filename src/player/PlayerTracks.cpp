#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QThreadPool>

#include <algorithm>
#include <cmath>

#include "App.h"
#include "PlayerPrivate.h"
#include "Settings.h"

// Tracks, chapters, playlist, loop, view and pictures of the film.

using namespace PlayerUtil;

static QVariantList tracksOf(const QVariantList& all, QLatin1String type) {
    QVariantList out;
    int n = 0;
    for (const QVariant& v : all) {
        const QVariantMap t = v.toMap();
        if (t["type"] != type) continue;
        out << QVariantMap{{"id", t["id"].toInt()}, {"title", t["title"].toString()}, {"language", languageName(t["lang"].toString())},
                           {"codec", codecName(t["codec"].toString())}, {"external", t["external"].toBool()},
                           {"selected", t["selected"].toBool()}, {"label", trackLabel(t, ++n)}};
    }
    // Two tracks that read the same get told apart by their codec, or a number.
    QHash<QString, int> seen;
    for (const QVariant& v : std::as_const(out)) ++seen[v.toMap()["label"].toString()];
    QHash<QString, int> count;
    for (QVariant& v : out) {
        QVariantMap t = v.toMap();
        const QString label = t["label"].toString();
        if (seen[label] < 2) continue;
        t["label"] = QStringLiteral("%1 (%2)").arg(label).arg(++count[label]);
        v = t;
    }
    return out;
}

static int selectedOf(const QVariantList& all, QLatin1String type) {
    for (const QVariant& v : all)
        if (const QVariantMap t = v.toMap(); t["type"] == type && t["selected"].toBool() && t.value("main-selection", 0).toInt() == 0)
            return t["id"].toInt();
    return 0;
}

QVariantList MpvPlayer::audioTracks() const { return d->film.loaded ? tracksOf(d->raw.tracks, QLatin1String("audio")) : QVariantList(); }

QVariantList MpvPlayer::subtitleTracks() const {
    if (!d->film.loaded) return {};
    QVariantList l = tracksOf(d->raw.tracks, QLatin1String("sub"));
    if (!Settings::instance()->subtitlesOn())
        for (QVariant& v : l) { QVariantMap t = v.toMap(); t["selected"] = false; v = t; }
    return l;
}

int MpvPlayer::audioTrack() const { return d->film.loaded ? selectedOf(d->raw.tracks, QLatin1String("audio")) : 0; }

int MpvPlayer::subtitleTrack() const {
    return d->film.loaded && Settings::instance()->subtitlesOn() ? selectedOf(d->raw.tracks, QLatin1String("sub")) : 0;
}

void MpvPlayer::setAudioTrack(int id) { d->set("aid", id > 0 ? QVariant(id) : QVariant(QStringLiteral("no"))); }

void MpvPlayer::setSubtitleTrack(int id) {
    // Off keeps the chosen track, so switching on again brings the same one back.
    if (id > 0) {
        d->set("sid", id);
        for (QVariant& v : d->raw.tracks) { // at once, so that switching on does not pick another
            QVariantMap t = v.toMap();
            if (t["type"] != QLatin1String("sub")) continue;
            t["selected"] = t["id"].toInt() == id;
            v = t;
        }
    }
    if (Settings::instance()->subtitlesOn() != (id > 0)) Settings::instance()->setSubtitlesOn(id > 0);
    else emit tracksChanged();
}

static QString labelOf(const QVariantList& tracks, int id) {
    for (const QVariant& v : tracks)
        if (v.toMap()["id"].toInt() == id) return v.toMap()["label"].toString();
    return {};
}

void MpvPlayer::cycleSubtitle() {
    const QVariantList l = subtitleTracks();
    if (l.isEmpty()) { emit osd(tr("This film has no subtitles")); return; }
    const int now = subtitleTrack();
    int next = l.first().toMap()["id"].toInt();
    for (qsizetype i = 0; i < l.size(); ++i)
        if (l[i].toMap()["id"].toInt() == now) next = i + 1 < l.size() ? l[i + 1].toMap()["id"].toInt() : 0;
    setSubtitleTrack(next);
    emit osd(next ? tr("Subtitles: %1").arg(labelOf(l, next)) : tr("Subtitles off"));
}

void MpvPlayer::cycleAudio() {
    const QVariantList l = audioTracks();
    if (l.size() < 2) { emit osd(l.isEmpty() ? tr("This film has no sound") : tr("There is only one audio track")); return; }
    const int now = audioTrack();
    int next = l.first().toMap()["id"].toInt();
    for (qsizetype i = 0; i + 1 < l.size(); ++i)
        if (l[i].toMap()["id"].toInt() == now) next = l[i + 1].toMap()["id"].toInt();
    setAudioTrack(next);
    emit osd(tr("Audio: %1").arg(labelOf(l, next)));
}

void MpvPlayer::addSubtitle(const QString& path) {
    if (!d->film.loaded || path.isEmpty()) return;
    d->command({"sub-add", isUrl(path) ? path : QDir::toNativeSeparators(path), "select"}, [this, path](int error, const QVariant&) {
        if (error < 0) {
            emit failed(tr("%1 could not be read as subtitles. Try another file.").arg(QFileInfo(path).fileName()));
            return;
        }
        d->film.added.append({isUrl(path) ? path : QDir::toNativeSeparators(path), false});
        Settings::instance()->setSubtitlesOn(true);
        App::instance()->toast(tr("Subtitles loaded"), QStringLiteral("good"));
    });
}

void MpvPlayer::addExternalAudio(const QString& path) {
    if (!d->film.loaded || path.isEmpty()) return;
    d->command({"audio-add", isUrl(path) ? path : QDir::toNativeSeparators(path), "select"}, [this, path](int error, const QVariant&) {
        if (error < 0) emit failed(tr("%1 could not be read as sound. Try another file.").arg(QFileInfo(path).fileName()));
        else {
            d->film.added.append({isUrl(path) ? path : QDir::toNativeSeparators(path), true});
            App::instance()->toast(tr("Audio track loaded"), QStringLiteral("good"));
        }
    });
}

static QString signedSeconds(double s) {
    return (s > 0 ? QStringLiteral("+") : QString()) + QString::number(s, 'f', 2).remove(QRegularExpression(QStringLiteral("0$")));
}

void MpvPlayer::Private::applyDelays(FilmDelays::Pair d) {
    if (d.audio == audioDelay && d.subtitles == subDelay) return;
    if (d.audio != audioDelay) set("audio-delay", audioDelay = d.audio);
    if (d.subtitles != subDelay) set("sub-delay", subDelay = d.subtitles);
    emit q->delaysChanged();
}

void MpvPlayer::Private::rememberDelays() {
    if (!hasMedia || film.remote) return; // a film on the host's PC has no lasting address
    delays.remember(film.path, {audioDelay, subDelay});
    saveDelays.start();
}

QString MpvPlayer::Private::repeat() const { return q->m_guest ? QStringLiteral("off") : Settings::instance()->repeatMode(); }

double MpvPlayer::audioDelay() const { return d->audioDelay; }
void MpvPlayer::setAudioDelay(double s) {
    s = std::clamp(std::round(s * 1000) / 1000, -10.0, 10.0);
    if (!std::isfinite(s) || s == d->audioDelay) return;
    d->audioDelay = s;
    d->set("audio-delay", s);
    d->rememberDelays();
    emit delaysChanged();
    emit osd(tr("Audio delay %1 s").arg(signedSeconds(s)));
}
double MpvPlayer::subtitleDelay() const { return d->subDelay; }
void MpvPlayer::setSubtitleDelay(double s) {
    s = std::clamp(std::round(s * 1000) / 1000, -120.0, 120.0);
    if (!std::isfinite(s) || s == d->subDelay) return;
    d->subDelay = s;
    d->set("sub-delay", s);
    d->rememberDelays();
    emit delaysChanged();
    emit osd(tr("Subtitle delay %1 s").arg(signedSeconds(s)));
}

QVariantList MpvPlayer::chapters() const {
    QVariantList out;
    if (!d->film.loaded) return out;
    for (const QVariant& v : d->raw.chapters) {
        const QVariantMap c = v.toMap();
        const QString title = c["title"].toString().simplified();
        out << QVariantMap{{"title", title.isEmpty() ? tr("Chapter %1").arg(out.size() + 1) : title}, {"time", c["time"].toDouble()}};
    }
    return out;
}

QVariantList MpvPlayer::playlist() const {
    QVariantList out;
    for (qsizetype i = 0; i < d->raw.playlist.size(); ++i) {
        const QVariantMap e = d->raw.playlist[i].toMap();
        const QString path = e["filename"].toString();
        const bool now = i == d->raw.playlistPos;
        const QString title = now && path == d->film.path ? d->film.title
                              : e["title"].toString().isEmpty() ? cleanTitle(path) : e["title"].toString();
        out << QVariantMap{{"index", int(i)}, {"title", title}, {"path", path}, {"current", now}};
    }
    return out;
}

int MpvPlayer::playlistIndex() const { return d->raw.playlistPos; }
bool MpvPlayer::hasNext() const {
    const auto n = d->raw.playlist.size();
    return d->raw.playlistPos + 1 < n || (n > 1 && d->repeat() == QLatin1String("all")) ||
           (d->hasMedia && d->mayUseFolder() && !d->folderNext.isEmpty());
}
bool MpvPlayer::hasPrevious() const {
    return d->raw.playlistPos > 0 || (d->raw.playlist.size() > 1 && d->repeat() == QLatin1String("all"));
}

double MpvPlayer::loopStart() const { return d->raw.loopA; }
double MpvPlayer::loopEnd() const { return d->raw.loopB; }

void MpvPlayer::toggleLoopPoint() {
    if (!d->hasMedia || !d->film.loaded) return;
    auto& r = d->raw;
    const double t = currentTime();
    if (r.loopA < 0) {
        r.loopA = t;
        emit osd(tr("Loop from %1").arg(App::formatTime(t)));
    } else if (r.loopB < 0) {
        if (std::abs(t - r.loopA) < 0.2) return;
        r.loopB = std::max(t, r.loopA);
        r.loopA = std::min(t, r.loopA);
        emit osd(tr("Loop %1 to %2").arg(App::formatTime(r.loopA), App::formatTime(r.loopB)));
    } else {
        clearLoop();
        emit osd(tr("Loop off"));
        return;
    }
    d->set("ab-loop-a", r.loopA);
    d->set("ab-loop-b", r.loopB >= 0 ? QVariant(r.loopB) : QVariant(QStringLiteral("no")));
    emit loopChanged();
}

void MpvPlayer::clearLoop() {
    if (d->raw.loopA < 0 && d->raw.loopB < 0) return;
    d->raw.loopA = d->raw.loopB = -1;
    d->set("ab-loop-a", "no");
    d->set("ab-loop-b", "no");
    emit loopChanged();
}

QVariantList MpvPlayer::audioDevices() const {
    QVariantList out;
    for (const QVariant& v : d->raw.devices) {
        const QVariantMap m = v.toMap();
        const QString name = m["name"].toString();
        // mpv lists its own back ends too; people choose loudspeakers.
        if (name != QLatin1String("auto") && !name.startsWith(QLatin1String("wasapi/"))) continue;
        out << QVariantMap{{"name", name}, {"label", name == QLatin1String("auto") ? tr("Automatic") : m["description"].toString()}};
    }
    if (out.isEmpty()) out << QVariantMap{{"name", "auto"}, {"label", tr("Automatic")}};
    return out;
}

// ---------------------------------------------------------------- View

QString MpvPlayer::aspect() const { return d->aspect; }
double MpvPlayer::zoom() const { return d->zoom; }
int MpvPlayer::rotation() const { return d->rotation; }

void MpvPlayer::Private::applyView() {
    const bool fixed = aspect.contains(u':');
    set("video-aspect-override", fixed ? QVariant(aspect) : QVariant(QStringLiteral("no")));
    set("panscan", aspect == QLatin1String("fill") ? 1.0 : 0.0);
    set("video-zoom", std::log2(zoom));
    set("video-rotate", rotation);
}

void MpvPlayer::setAspect(const QString& a) {
    static const QStringList known{"auto", "16:9", "4:3", "21:9", "1:1", "fill"};
    if (a == d->aspect || !known.contains(a)) return;
    d->aspect = a;
    d->applyView();
    emit viewChanged();
    emit osd(a == QLatin1String("auto") ? tr("Original shape") : a == QLatin1String("fill") ? tr("Fill the window") : a);
}

void MpvPlayer::setZoom(double z) {
    z = std::isfinite(z) ? std::clamp(z, 0.25, 8.0) : 1.0;
    if (z == d->zoom) return;
    d->zoom = z;
    d->applyView();
    emit viewChanged();
    emit osd(tr("Zoom %1 %").arg(qRound(z * 100)));
}

void MpvPlayer::setRotation(int degrees) {
    degrees = ((degrees / 90 * 90) % 360 + 360) % 360;
    if (degrees == d->rotation) return;
    d->rotation = degrees;
    d->applyView();
    emit viewChanged();
}

// Out of the way of the controls. Subtitles that are higher up anyway stay where they are.
void MpvPlayer::Private::placeSubtitles() {
    const Settings* s = Settings::instance();
    double at = std::clamp(s->subPosition(), 0.0, 150.0);
    if (lift > 0 && s->subAlignY() == 2) at = std::min(at, 100 * (1 - lift) + 3);   // 3: part of the margin they have anyway
    set("sub-pos", at);
}
double MpvPlayer::subtitleLift() const { return d->lift; }
void MpvPlayer::setSubtitleLift(double share) {
    share = std::isfinite(share) ? std::clamp(share, 0.0, .6) : 0.0;
    if (share == d->lift) return;
    d->lift = share;
    d->placeSubtitles();
    emit viewChanged();
}

// ---------------------------------------------------------------- Pictures

void MpvPlayer::grabFrame(QSize maxSize, std::function<void(QImage)> done) {
    if (!d->shown) { QMetaObject::invokeMethod(this, [done] { done({}); }, Qt::QueuedConnection); return; }
    d->surface->grab(maxSize, std::move(done));
}

void MpvPlayer::screenshot(bool withSubtitles) {
    if (!d->shown) { emit osd(tr("There is no picture to save")); return; }
    QString dir = Settings::instance()->screenshotDir();
    if (dir.isEmpty())
        dir = Settings::testMode() ? Settings::dataDir() + "/screenshots"
                                   : QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/SyncPlay";
    QString name = d->film.title.left(80);
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]")), QStringLiteral(" "));
    const int t = int(currentTime());
    const QString base = dir + u'/' + name.simplified() + QString::asprintf(" %d.%02d.%02d", t / 3600, t / 60 % 60, t % 60);
    d->aside([dir, base] {
        if (!QDir().mkpath(dir)) return QString();
        QString file = base + ".png";
        for (int n = 2; QFileInfo::exists(file); ++n) file = QStringLiteral("%1 (%2).png").arg(base).arg(n);
        return file;
    }, [this, withSubtitles](const QString& file) {
        const auto report = [file](bool saved) {
            if (saved) App::instance()->toast(tr("Picture saved to %1").arg(QDir::toNativeSeparators(QFileInfo(file).path())), QStringLiteral("good"));
            else App::instance()->toast(tr("The picture could not be saved. Choose another folder in the settings."), QStringLiteral("bad"));
        };
        if (file.isEmpty()) { report(false); return; }
        const QString gamma = d->raw.video["gamma"].toString();
        if (gamma == QLatin1String("pq") || gamma == QLatin1String("hlg")) {
            // A raw HDR frame looks grey in every picture viewer. Save what the screen shows.
            grabFrame({}, [this, report, file](QImage image) {
                d->aside([file, image] { return !image.isNull() && image.save(file); }, report);
            });
            return;
        }
        d->command({"screenshot-to-file", QDir::toNativeSeparators(file), withSubtitles ? "subtitles" : "video"},
                   [report](int error, const QVariant&) { report(error >= 0); });
    });
}
