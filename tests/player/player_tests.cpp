// player_tests            all groups at once, each in its own process
// player_tests <group>    one of them
#include "crash.h"
#include "fakes.h"
#include "harness.h"
#include "server.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <mpv/client.h>
#include <psapi.h>
#include <d3d11.h>
#include <rhi/qrhi.h>

static int g_failed = 0, g_checks = 0;
static QElapsedTimer g_clock;
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_failed; printf("  FAILED line %d at %.1f s: %s\n", __LINE__, g_clock.elapsed() / 1000.0, #x); } } while (0)
#define SAME(a, b) do { ++g_checks; const auto x = (a); const auto y = (b); if (!(x == y)) { ++g_failed; \
    qWarning().noquote() << "  FAILED line" << __LINE__ << #a << "is" << x << "not" << y; } } while (0)
#define CLOSE(a, b, by) do { ++g_checks; const double x = (a), y = (b); if (!(std::abs(x - y) <= (by))) { ++g_failed; \
    printf("  FAILED line %d at %.1f s: %s is %.3f, not %.3f\n", __LINE__, g_clock.elapsed() / 1000.0, #a, x, y); } } while (0)

static MpvPlayer* P() { return MpvPlayer::instance(); }
static auto& D() { return PlayerProbe::d(); }
static Settings* S() { return Settings::instance(); }
static QString mine(const char* name) { return QDir::toNativeSeparators(QStringLiteral(TEST_CLIPS "/") + QLatin1String(name)); }
static QString prop(const char* n) {
    char* x = mpv_get_property_string(P()->mpv(), n);
    const QString r = x ? QString::fromUtf8(x) : QString();
    mpv_free(x);
    return r;
}
static bool picture(int ms = 8000) { return waitFor([] { return P()->pictureShown() && !P()->loading() && !P()->isSeeking(); }, ms); }

// Counts signals from now on.
struct Count {
    int n = 0;
    QMetaObject::Connection c;
    template <class F> explicit Count(F signal) { c = QObject::connect(P(), signal, P(), [this] { ++n; }); }
    ~Count() { QObject::disconnect(c); }
    bool reached(int want = 1, int ms = 5000) { return waitFor([&] { return n >= want; }, ms); }
};
struct Failures {
    QStringList list;
    QMetaObject::Connection c = QObject::connect(P(), &MpvPlayer::failed, P(), [this](const QString& m) { list << m; });
    ~Failures() { QObject::disconnect(c); }
    bool any(int ms = 6000) { return waitFor([&] { return !list.isEmpty(); }, ms); }
};

// ---------------------------------------------------------------- playing one file

static void playing() {
    Stage s;
    Count loaded(&MpvPlayer::fileLoaded), landed(&MpvPlayer::seekLanded);
    CHECK(!P()->hasMedia() && P()->currentTime() == 0);
    P()->seek(5); // nothing open: nothing happens
    P()->play();
    CHECK(!P()->isPlaying());
    P()->open(media("film1080.mkv"));
    CHECK(P()->hasMedia() && P()->loading() && P()->isSeeking());
    CHECK(picture());
    SAME(loaded.n, 1);
    CLOSE(P()->duration(), 60, 0.1);
    SAME(P()->title(), QStringLiteral("Test film"));
    SAME(P()->videoInfo(), QStringLiteral("1080p, H.264, 24 fps"));
    SAME(P()->videoSize(), QSize(1920, 1080));
    SAME(prop("hwdec-current"), QStringLiteral("d3d11va"));

    // The clock runs evenly: the sync engine compares it to within 50 ms.
    CHECK(waitFor([] { return P()->currentTime() > 1; }));
    QElapsedTimer t;
    t.start();
    const double from = P()->currentTime();
    double last = from, worst = 0;
    int signals_ = 0;
    const auto c = QObject::connect(P(), &MpvPlayer::positionChanged, P(), [&] { ++signals_; });
    while (t.elapsed() < 1500) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        const double now = P()->currentTime();
        worst = std::max(worst, std::abs(now - from - t.nsecsElapsed() / 1e9));
        CHECK(now >= last - 0.002);
        last = now;
    }
    QObject::disconnect(c);
    CHECK(worst < 0.05);
    CHECK(signals_ >= 10 && signals_ <= 20);
    printf("  clock error %.0f ms, %d position signals in 1.5 s\n", worst * 1000, signals_);

    // Seeking: at once in the interface, exact, and announced when it has landed.
    landed.n = 0;
    P()->seek(30.5);
    CLOSE(P()->currentTime(), 30.5, 0.001);
    CHECK(P()->isSeeking());
    CHECK(landed.reached());
    CLOSE(P()->currentTime(), 30.5, 0.08);
    P()->pause();
    run(150);
    const double held = P()->currentTime();
    run(300);
    CLOSE(P()->currentTime(), held, 0.001);
    CHECK(!P()->isPlaying() && !D().awake);
    landed.n = 0;
    for (int i = 0; i < 20; ++i) { P()->seek(10 + i); run(15); } // a held key
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CLOSE(P()->currentTime(), 29, 0.06);
    run(200);
    CHECK(landed.n >= 1);
    for (int i = 0; i < 15; ++i) { P()->scrub(40 - i); run(15); }
    P()->seek(25);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CLOSE(P()->currentTime(), 25, 0.06);
    CLOSE(prop("time-pos").toDouble(), 25, 0.06);

    landed.n = 0;
    P()->stepFrame(1);
    CHECK(landed.reached());
    CLOSE(P()->currentTime(), 25 + 1 / 24.0, 0.03);
    P()->stepFrame(-1);
    CHECK(landed.reached(2));
    CLOSE(P()->currentTime(), 25, 0.03);

    // Tracks and chapters, in words.
    SAME(int(P()->audioTracks().size()), 2);
    printf("  audio: %s | %s; subtitles: %s\n", qPrintable(P()->audioTracks()[0].toMap()["label"].toString()),
           qPrintable(P()->audioTracks()[1].toMap()["label"].toString()), qPrintable(P()->subtitleTracks().value(0).toMap()["label"].toString()));
    CHECK(P()->audioTracks()[1].toMap()["label"].toString().startsWith("Persian"));
    P()->setAudioTrack(2);
    CHECK(waitFor([] { return P()->audioTrack() == 2 && prop("aid") == "2"; }));
    const int subs = int(P()->subtitleTracks().size());
    P()->addSubtitle(mine("side.srt"));
    CHECK(waitFor([&] { return P()->subtitleTracks().size() == subs + 1; }));
    P()->setSubtitleTrack(0);
    CHECK(waitFor([] { return P()->subtitleTrack() == 0; }));
    P()->setSubtitleDelay(1.5);
    CHECK(waitFor([] { return std::abs(prop("sub-delay").toDouble() - 1.5) < 0.01; }));
    SAME(int(P()->chapters().size()), 3);
    SAME(P()->chapters()[1].toMap()["title"].toString(), QStringLiteral("The harbour"));
    CLOSE(P()->chapters()[2].toMap()["time"].toDouble(), 40, 0.01);

    // A-B loop.
    P()->seek(10);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    P()->toggleLoopPoint();
    P()->seek(10.6);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    P()->toggleLoopPoint();
    CLOSE(P()->loopStart(), 10, 0.06);
    P()->play();
    run(1300);
    CHECK(P()->currentTime() < 10.75 && P()->currentTime() > 9.9);
    P()->toggleLoopPoint();
    SAME(P()->loopStart(), -1.0);

    // Speed: exactly what was chosen (guests: see lists()).
    P()->setSpeed(1.52);
    SAME(P()->playSpeed(), 1.52);
    P()->setSpeed(1);

    P()->setAspect("4:3"); P()->setZoom(1.5); P()->setRotation(90);
    CHECK(waitFor([] { return prop("video-rotate") == "90"; }));
    P()->setAspect("auto"); P()->setZoom(1); P()->setRotation(0);
    P()->setStatsOn(true);
    CHECK(waitFor([] { return P()->stats().size() > 4; }));
    P()->setStatsOn(false);
    CHECK(D().awake);

    QImage frame;
    P()->grabFrame({320, 320}, [&](QImage i) { frame = i; });
    CHECK(waitFor([&] { return !frame.isNull(); }));
    SAME(frame.size(), QSize(320, 180));
    S()->setScreenshotDir(QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/shots");
    P()->screenshot();
    CHECK(waitFor([] { return !QDir(S()->screenshotDir()).entryList({"*.png"}).isEmpty() && !fakes::toasts.isEmpty(); }));

    P()->closeMedia();
    CHECK(!P()->hasMedia() && !P()->isPlaying() && P()->path().isEmpty());
    run(200);
    CHECK(!P()->hasMedia());
    SAME(D().refused, 0);
}

// ---------------------------------------------------------------- what is on screen

static bool reddish(QColor c) { return c.red() > 150 && c.green() < 90 && c.blue() < 90; }

static void screen() {
    Stage s;
    run(100); // a window without a film
    P()->open(mine("red.mkv"));
    CHECK(picture());
    QImage im = s.window.grabWindow();
    CHECK(reddish(im.pixelColor(im.width() / 2, im.height() / 2)));
    s.window.resize(960, 960); // bars above and below
    CHECK(waitFor([&] { im = s.window.grabWindow(); return im.height() == im.width() && im.pixelColor(im.width() / 2, 20).lightness() < 12; }));
    CHECK(reddish(im.pixelColor(im.width() / 2, im.height() / 2)));

    // Colour of the picture, only while somebody listens.
    int colors = 0;
    CHECK(!P()->pictureColor().isValid());
    const auto c = QObject::connect(P(), &MpvPlayer::pictureColorChanged, P(), [&] { ++colors; });
    CHECK(waitFor([&] { return colors > 0; }));
    CHECK(reddish(P()->pictureColor()));
    QObject::disconnect(c);

    // Paused: not one frame more.
    P()->pause();
    run(500);
    const quint64 drawn = D().surface->drawn();
    run(700);
    SAME(D().surface->drawn(), drawn);
    P()->play();

    // The window goes away and comes back; the film goes on meanwhile.
    s.window.hide();
    run(700);
    const double t = P()->currentTime();
    run(500);
    CLOSE(P()->currentTime(), t + 0.5, 0.15);
    s.window.show();
    const quint64 before = D().surface->drawn();
    CHECK(waitFor([&] { return D().surface->drawn() > before + 5; }));

    // The graphics device is lost: everything of it is freed and made again.
    s.window.setPersistentGraphics(false);
    s.window.setPersistentSceneGraph(false);
    for (int i = 0; i < 3; ++i) {
        if (i == 2) { P()->pause(); run(200); }
        s.window.hide();
        CHECK(waitFor([] { return !D().surface->ready(); }));
        CHECK(!P()->pictureShown());
        const double lost = P()->currentTime();
        run(300);
        CHECK((P()->currentTime() > lost + 0.1) == (i < 2) && P()->hasMedia());
        s.window.show();
        CHECK(waitFor([] { return P()->pictureShown(); }));
        CLOSE(P()->currentTime(), lost + (i < 2 ? 0.5 : 0), i < 2 ? 0.9 : 0.06);
        im = s.window.grabWindow();
        CHECK(reddish(im.pixelColor(im.width() / 2, im.height() / 2)));
    }

    // The item is replaced, as when the interface switches layouts.
    delete s.film;
    run(200);
    s.film = new VideoItem(s.window.contentItem());
    s.fit();
    CHECK(waitFor([&] { im = s.window.grabWindow(); return reddish(im.pixelColor(im.width() / 2, im.height() / 2)); }));

    // A new size means a new texture. The old one must outlive the frame: glass panels have
    // already recorded passes that read it (crashed about 1 start in 13).
    {
        std::atomic<int> replaced{0}, freed{0};
        ID3D11Texture2D* held = nullptr; // render thread
        const auto native = [] {
            FilmTexture* t = D().surface->texture();
            return t && t->rhiTexture() ? reinterpret_cast<ID3D11Texture2D*>(t->rhiTexture()->nativeTexture().object) : nullptr;
        };
        const auto a = QObject::connect(&s.window, &QQuickWindow::beforeRendering, &s.window, [&] {
            held = native();
            if (held) held->AddRef();
        }, Qt::DirectConnection);
        const auto b = QObject::connect(&s.window, &QQuickWindow::beforeRenderPassRecording, &s.window, [&] {
            if (!held) return;
            replaced += native() != held;
            freed += std::exchange(held, nullptr)->Release() == 0;
        }, Qt::DirectConnection);
        for (int i = 0; i < 12; ++i) { s.window.resize(700 + i * 10, 500); run(25); }
        s.window.grabWindow(); // the render thread is done with the lambdas after this
        QObject::disconnect(a);
        QObject::disconnect(b);
        CHECK(replaced > 3);
        SAME(freed.load(), 0);
    }

    // Dragging an edge.
    P()->open(media("film1080.mkv"));
    CHECK(picture());
    run(300);
    const int drops = prop("frame-drop-count").toInt();
    double worst = 0;
    QElapsedTimer storm;
    storm.start();
    for (int i = 0; storm.elapsed() < 2500; ++i) {
        QElapsedTimer one;
        one.start();
        s.window.resize(600 + (i * 37) % 900, 400 + (i * 23) % 500);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 4);
        worst = std::max(worst, one.nsecsElapsed() / 1e6);
        QThread::msleep(2);
    }
    printf("  resize storm: worst step %.0f ms, %d frames dropped\n", worst, prop("frame-drop-count").toInt() - drops);
    CHECK(worst < 700);
    s.window.resize(801, 451);
    run(300);
    im = s.window.grabWindow();
    im.save(QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/storm.png");
    CHECK(im.pixelColor(40, im.height() / 2).red() > 150);
    s.window.resize(1, 1);
    run(100);
    printf("  smallest window: %d x %d\n", s.window.width(), s.window.height());
    s.window.resize(640, 360);
    CHECK(waitFor([&] { im = s.window.grabWindow(); return im.height() > 300 && im.pixelColor(30, 200).red() > 150; }));
    im.save(QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/small.png");

    // HDR on this SDR window: named, tone-mapped, and saved as it looks on screen.
    P()->open(media("uhdhdr.mkv"));
    CHECK(picture());
    SAME(P()->videoInfo(), QStringLiteral("4K HDR, HEVC, 24 fps"));
    P()->setStatsOn(true);
    CHECK(waitFor([] { return P()->stats().size() > 6; }));
    run(1200);
    for (const QVariant& v : P()->stats()) printf("    %s: %s\n", qPrintable(v.toMap()["name"].toString()), v.toMap()["value"].toString().toUtf8().constData());
    P()->setStatsOn(false);
    S()->setScreenshotDir(QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/shots");
    P()->screenshot();
    CHECK(waitFor([] { return !QDir(S()->screenshotDir()).entryList({"*.png"}).isEmpty() && !fakes::toasts.isEmpty(); }));
    printf("  toast: %s\n", qPrintable(fakes::toasts.value(0)));

    // Every setting reaches mpv, and mpv knows every one of them.
    for (const char* q : {"fast", "high", "auto"}) { S()->setVideoQuality(q); run(120); }
    S()->setVolume(130); S()->setMuted(true); S()->setMuted(false);
    S()->setHardwareDecoding(false);
    CHECK(waitFor([] { return prop("hwdec-current") == "no"; }));
    S()->setHardwareDecoding(true);
    CHECK(waitFor([] { return prop("hwdec-current") == "d3d11va"; }));
    S()->setNormalizeAudio(true); run(100); S()->setNormalizeAudio(false);
    S()->setBrightness(10); S()->setContrast(-10); S()->setSaturation(5); S()->setGamma(3); S()->setHue(-4);
    S()->setToneMapping("mobius"); S()->setToneMappingParam(0.4); S()->setTargetPeak(203);
    S()->setToneMapping("auto"); S()->setToneMappingParam(0); S()->setTargetPeak(0);
    S()->setSubFont("Segoe UI"); S()->setSubSize(60); S()->setSubColor(QColor(255, 220, 0)); S()->setSubOpacity(0.7);
    S()->setSubBorder(3.5); S()->setSubShadow(2); S()->setSubSpacing(1.5); S()->setSubPosition(80); S()->setSubMarginX(30);
    S()->setSubMarginY(12); S()->setSubAlignX(0); S()->setSubAlignY(0); S()->setSubBold(true); S()->setSubItalic(true);
    S()->setSubOverrideStyle(true); S()->setSubtitlesOn(false); S()->setSubtitlesOn(true);
    for (const char* q : {"best", "2160", "720", "audio"}) S()->setStreamQuality(q);
    S()->setUseSystemProxy(true); S()->setUseSystemProxy(false);
    S()->setAudioDevice("wasapi/{not-there}"); run(50); S()->setAudioDevice("auto");
    run(300);
    SAME(prop("volume").toDouble(), 130.0);
    CHECK(prop("sub-color").contains("FFDC00", Qt::CaseInsensitive));
    P()->setDuck(0.3);
    CHECK(waitFor([] { return prop("volume-gain").toDouble() < -8; }));
    SAME(prop("volume").toDouble(), 130.0);
    P()->setDuck(1);
    CHECK(waitFor([] { return std::abs(prop("volume-gain").toDouble()) < 0.01; }));
    SAME(D().refused, 0);
}

// ---------------------------------------------------------------- lists and ends

static void lists() {
    Stage s;
    QTemporaryDir dir;
    for (const char* n : {"Show 10.mkv", "Show 2.mkv", "Show 1.mkv"}) QFile::copy(mine("short.mkv"), dir.filePath(n));
    QFile::copy(mine("side.srt"), dir.filePath("Show 3.txt"));
    const auto in = [&](const char* n) { return QDir::toNativeSeparators(dir.filePath(n)); };
    const auto name = [] { return QFileInfo(P()->path()).fileName(); };
    const auto toEnd = [] { P()->seek(P()->duration() - 0.3); };

    // The next file of the folder, in the order people count.
    S()->setAutoNextInFolder(true);
    P()->open(in("Show 2.mkv"));
    CHECK(picture());
    CHECK(waitFor([] { return P()->hasNext(); }));
    toEnd();
    CHECK(waitFor([&] { return name() == "Show 10.mkv" && !P()->loading(); }, 8000));
    CHECK(P()->isPlaying() && !P()->ended());
    CHECK(P()->currentTime() < 2);
    toEnd(); // the last one
    CHECK(waitFor([] { return P()->ended(); }, 8000));
    CHECK(!P()->isPlaying());
    CLOSE(P()->currentTime(), P()->duration(), 0.05);
    P()->play(); // from the beginning
    CHECK(waitFor([] { return !P()->ended() && !P()->isSeeking() && P()->currentTime() < 2; }));
    CHECK(P()->isPlaying());

    // Never by itself while people watch together, or when switched off.
    P()->setRoomActive(true);
    P()->open(in("Show 1.mkv"));
    CHECK(picture());
    run(100);
    CHECK(!P()->hasNext());
    toEnd();
    CHECK(waitFor([] { return P()->ended(); }, 8000));
    SAME(name(), QStringLiteral("Show 1.mkv"));
    // Back into the film after its end: it plays on, for a host too, also when the bar was dragged.
    P()->seek(1);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CHECK(P()->isPlaying() && P()->currentTime() < 3);
    toEnd();
    CHECK(waitFor([] { return P()->ended(); }, 8000));
    P()->scrub(2);
    CHECK(!P()->ended() && !P()->isPlaying());
    P()->seek(1);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CHECK(P()->isPlaying());
    // A guest's film waits for the host.
    P()->setRoomActive(true, true);
    toEnd();
    CHECK(waitFor([] { return P()->ended(); }, 8000));
    P()->seek(1);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CHECK(!P()->isPlaying() && !P()->ended());
    P()->setRoomActive(false);
    S()->setAutoNextInFolder(false);
    P()->open(in("Show 1.mkv"));
    CHECK(picture());
    toEnd();
    CHECK(waitFor([] { return P()->ended(); }, 8000));

    // Repeat one.
    S()->setRepeatMode("one");
    P()->play();
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    toEnd();
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CHECK(waitFor([] { return P()->currentTime() < 2; }));
    CHECK(P()->isPlaying() && !P()->ended());

    // A list, repeated.
    S()->setRepeatMode("all");
    P()->openMany({in("Show 1.mkv"), in("Show 2.mkv")});
    CHECK(picture());
    SAME(int(P()->playlist().size()), 2);
    CHECK(P()->hasNext());
    P()->next();
    CHECK(waitFor([&] { return name() == "Show 2.mkv" && P()->playlistIndex() == 1 && !P()->loading(); }));
    toEnd();
    CHECK(waitFor([&] { return name() == "Show 1.mkv" && !P()->loading(); }, 8000));
    P()->openMany({in("Show 10.mkv")}, true);
    CHECK(waitFor([] { return P()->playlist().size() == 3; }));
    P()->playlistMove(2, 0);
    CHECK(waitFor([] { return P()->playlistIndex() == 1; }));
    SAME(P()->playlist()[0].toMap()["path"].toString(), in("Show 10.mkv"));
    P()->previous();
    CHECK(waitFor([&] { return name() == "Show 10.mkv" && !P()->loading(); }));
    P()->playlistRemove(0); // the one that plays
    CHECK(waitFor([&] { return name() == "Show 1.mkv" && P()->playlist().size() == 2 && !P()->loading(); }));
    P()->playlistShuffle();
    run(150);
    SAME(P()->playlistIndex(), 0);
    SAME(name(), QStringLiteral("Show 1.mkv"));
    // A guest does not repeat alone, whatever the setting says; a host does.
    for (const char* mode : {"one", "all"}) {
        S()->setRepeatMode(mode);
        P()->setRoomActive(true, true);
        P()->open(in("Show 10.mkv"));
        CHECK(picture());
        toEnd();
        CHECK(waitFor([] { return P()->ended(); }, 8000));
        CLOSE(P()->currentTime(), P()->duration(), 0.05);
    }
    P()->setRoomActive(true, false);
    P()->play();
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    toEnd();
    CHECK(waitFor([] { return !P()->isSeeking() && P()->currentTime() > 5; }));
    CHECK(waitFor([] { return P()->currentTime() < 2 && !P()->ended(); }));
    P()->setRoomActive(false);
    S()->setRepeatMode("off");

    // While a guest catches up, the shown speed stands still; everybody else sees what they chose.
    {
        const double chosen = P()->speed();
        P()->setRoomActive(true, true);
        P()->setSpeed(1.0);
        Count told(&MpvPlayer::speedChanged);
        for (double v : {1.0025, 1.03, 1.06, 0.94, 0.97, 1.0}) {
            P()->setSpeed(v);
            CLOSE(P()->speed(), v, 1e-9); // sync is told the real one
            SAME(P()->playSpeed(), 1.0);
        }
        SAME(told.n, 0);
        for (double v : {1.25 * 1.06, 1.25 * 0.94, 1.25}) { P()->setSpeed(v); SAME(P()->playSpeed(), 1.25); }
        SAME(told.n, 1);
        P()->setRoomActive(true, false); // the host
        P()->setSpeed(1.05);
        SAME(P()->playSpeed(), 1.05);
        P()->setRoomActive(false);
        P()->setSpeed(0.95);
        SAME(P()->playSpeed(), 0.95);
        P()->setSpeed(chosen);
    }

    // Delays belong to the film.
    P()->openMany({in("Show 1.mkv"), in("Show 2.mkv"), in("Show 10.mkv")});
    CHECK(picture());
    P()->setAudioDelay(0.25);
    P()->setSubtitleDelay(-1.5);
    P()->next();
    CHECK(waitFor([&] { return name() == "Show 2.mkv" && !P()->loading(); }));
    CHECK(P()->audioDelay() == 0 && P()->subtitleDelay() == 0);
    CLOSE(prop("audio-delay").toDouble(), 0, 0.001);
    P()->previous();
    CHECK(waitFor([&] { return name() == "Show 1.mkv" && !P()->loading(); }));
    CHECK(P()->audioDelay() == 0.25 && P()->subtitleDelay() == -1.5);
    CLOSE(prop("audio-delay").toDouble(), 0.25, 0.001);
    CLOSE(prop("sub-delay").toDouble(), -1.5, 0.001);
    run(1700); // written by itself
    {
        FilmDelays again; // as after a restart
        CHECK(again.of(in("SHOW 1.mkv")).audio == 0.25 && again.of(in("Show 1.mkv")).subtitles == -1.5);
        CHECK(again.of(in("Show 2.mkv")).audio == 0);
        QFile f(QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/film-delays.json");
        CHECK(f.open(QIODevice::ReadOnly) && !f.readAll().contains("Show"));
        for (int i = 0; i < 400; ++i) again.remember(QStringLiteral("C:/%1.mkv").arg(i), {1, 1});
        CHECK(again.of("C:/399.mkv").audio == 1);
        f.close();
        CHECK(again.writer()());
        CHECK(f.open(QIODevice::ReadOnly));
        SAME(int(QJsonDocument::fromJson(f.readAll()).object().size()), 300);
    }

    // The list is emptied, the film goes on.
    SAME(int(P()->playlist().size()), 3);
    const double before = P()->currentTime();
    P()->clearPlaylist();
    CHECK(waitFor([] { return P()->playlist().size() == 1; }));
    SAME(name(), QStringLiteral("Show 1.mkv"));
    CHECK(P()->isPlaying() && P()->currentTime() >= before && !P()->hasNext() && !P()->hasPrevious());

    // One film after another in quick succession: the last one wins.
    for (int i = 0; i < 6; ++i) { P()->open(in(i % 2 ? "Show 1.mkv" : "Show 2.mkv")); run(i * 12); }
    CHECK(picture());
    SAME(name(), QStringLiteral("Show 1.mkv"));

    // A folder is its films.
    P()->open(dir.path());
    CHECK(waitFor([] { return P()->playlist().size() == 3; }));
    CHECK(picture());
    SAME(name(), QStringLiteral("Show 1.mkv"));

    // Names as people have them.
    const QString odd = QDir::toNativeSeparators(dir.filePath(QString::fromUtf8("فیلم #1 100% [x], 'é'.mkv")));
    CHECK(QFile::copy(mine("short.mkv"), odd));
    P()->open(QUrl::fromLocalFile(odd).toString());
    CHECK(picture());
    SAME(P()->path(), odd);
    P()->openMany({in("Show 1.mkv")}, true);
    CHECK(waitFor([] { return P()->playlist().size() == 2; }));
    SAME(P()->playlist()[0].toMap()["path"].toString(), odd);

    // Where it was left last time.
    fakes::resume[in("Show 2.mkv")] = 5.4;
    fakes::toasts.clear();
    P()->open(in("Show 2.mkv"));
    CHECK(picture());
    CLOSE(P()->currentTime(), 5.4, 0.4);
    CHECK(!fakes::toasts.isEmpty());
    P()->open(in("Show 2.mkv"), 1); // told where to begin
    CHECK(picture());
    CLOSE(P()->currentTime(), 1, 0.4);
    P()->open(in("Show 1.mkv"));
    P()->seek(3); // before it is open
    CHECK(picture());
    CLOSE(P()->currentTime(), 3, 0.4);

    // Failures are said once, in words.
    Failures f;
    P()->open(in("gone.mkv"));
    CHECK(f.any());
    CHECK(!P()->hasMedia());
    run(100);
    SAME(int(f.list.size()), 1);
    printf("  missing: %s\n", qPrintable(f.list.value(0)));
    f.list.clear();
    P()->open(in("Show 3.txt"));
    CHECK(f.any());
    printf("  not a film: %s\n", qPrintable(f.list.value(0)));
    f.list.clear();
    P()->open("javascript:alert(1)");
    CHECK(f.any());
    printf("  odd link: %s\n", qPrintable(f.list.value(0)));

    // Sound alone.
    P()->open(mine("tone.m4a"));
    CHECK(waitFor([] { return P()->hasMedia() && !P()->loading() && P()->currentTime() > 0.2; }));
    CHECK(!P()->hasVideo() && !P()->pictureShown());
    SAME(D().refused, 0);
}

// ---------------------------------------------------------------- network streams

static void streams() {
    Stage s;
    BadServer web(QStringLiteral(TEST_CLIPS));
    D().backoffMs = 100;
    D().stallMs = 1500;
    const qint64 half = 491000; // about 10 s into red.mkv
    Failures f;

    // Broken off in the middle, healed a little later: the film goes on where it was.
    web.limit = half;
    P()->open(web.url("red.mkv"), 8.5);
    CHECK(picture());
    CHECK(P()->isStream() && !P()->isLive());
    Count started(&MpvPlayer::reloadStarted), finished(&MpvPlayer::reloadFinished), ends(&MpvPlayer::endedChanged);
    double least = 100;
    const auto c = QObject::connect(P(), &MpvPlayer::positionChanged, P(), [&] { least = std::min(least, P()->currentTime()); });
    QElapsedTimer t;
    t.start();
    CHECK(started.reached(1, 12000));
    printf("  broken off: noticed after %.1f s\n", t.elapsed() / 1000.0);
    CHECK(P()->recovering() && P()->recoverAttempt() >= 1);
    web.limit = -1;
    CHECK(finished.reached(1, 12000));
    CHECK(waitFor([] { return P()->currentTime() > 11 && !P()->isSeeking(); }, 8000));
    CHECK(least > 8);
    SAME(ends.n, 0);
    SAME(int(f.list.size()), 0);
    QObject::disconnect(c);

    // The connection goes silent.
    web.limit = half;
    web.hold = true;
    P()->open(web.url("red.mkv"), 9);
    CHECK(picture());
    started.n = finished.n = 0;
    CHECK(started.reached(1, 10000));
    web.limit = -1;
    web.hold = false;
    CHECK(finished.reached(1, 10000));
    CHECK(waitFor([] { return P()->currentTime() > 10.5 && !P()->isSeeking(); }));

    // Stop means stop: nothing comes back by itself.
    web.limit = half;
    P()->open(web.url("red.mkv"), 9);
    CHECK(picture());
    started.n = 0;
    CHECK(started.reached(1, 12000));
    P()->closeMedia();
    web.limit = -1;
    run(1200);
    CHECK(!P()->hasMedia() && prop("idle-active") == "yes");

    // It stays away: five tries, then a sentence, then again by hand.
    web.limit = half;
    P()->open(web.url("red.mkv"), 9);
    CHECK(picture());
    started.n = 0;
    CHECK(started.reached(1, 12000));
    web.status = 503;
    f.list.clear();
    CHECK(f.any(20000));
    printf("  lost: %s\n", qPrintable(f.list.value(0)));
    CHECK(P()->hasMedia() && !P()->isPlaying() && !P()->recovering());
    CHECK(P()->gaveUp()); // stays, for a lasting line on screen
    const double lost = P()->currentTime();
    CLOSE(lost, 10, 1);
    web.status = 200;
    web.limit = -1;
    P()->play();
    CHECK(!P()->gaveUp());
    CHECK(waitFor([&] { return P()->currentTime() > lost + 0.5 && !P()->isSeeking(); }, 8000));
    D().recovery.gaveUp = true; // lost again, and this time something else is opened
    D().bufferingChanged();
    CHECK(P()->gaveUp());
    P()->closeMedia();
    CHECK(!P()->gaveUp());

    // A real end is an end.
    P()->open(web.url("short.mkv"), 5);
    CHECK(picture());
    CHECK(waitFor([] { return P()->ended(); }, 8000));

    f.list.clear();
    P()->open(web.url("nothing.mkv"));
    CHECK(f.any());
    CHECK(!P()->hasMedia());
    printf("  not there: %s\n", qPrintable(f.list.value(0)));

    // A web page needs yt-dlp.
    f.list.clear();
    P()->open(web.url("watch?v=1"));
    CHECK(f.any());
    printf("  page: %s\n", qPrintable(f.list.value(0)));

    // With it (a stand-in), the page's film plays, in the quality that was asked for.
    const QString tools = QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/tools";
    QDir().mkpath(tools);
    CHECK(QFile::copy(FAKE_YTDLP, tools + "/yt-dlp.exe"));
    S()->setStreamQuality("720");
    const auto asked = [&] {
        QFile l(tools + "/yt-dlp.exe.log");
        const QString all = l.open(QIODevice::ReadOnly) ? QString::fromUtf8(l.readAll()) : QString();
        l.close();
        l.remove();
        return all;
    };
    f.list.clear();
    P()->open(web.url("watch?v=red.mkv"));
    CHECK(picture(10000));
    CHECK(waitFor([] { return P()->title() == "A clip from a page"; }));
    SAME(P()->path(), web.url("watch?v=red.mkv"));
    CHECK(asked().contains("height<=?720"));
    // Another quality in the middle of the film: the same film goes on at the same place.
    P()->seek(9);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    finished.n = 0;
    S()->setStreamQuality("480");
    CHECK(finished.reached(1, 10000));
    CLOSE(P()->currentTime(), 9.5, 1);
    CHECK(asked().contains("height<=?480"));
    S()->setStreamQuality("best");
    // "Best" is 4K here, but this PC (pretended) drops frames though everything is loaded.
    {
        BadServer big(QStringLiteral(TEST_MEDIA));
        P()->open(big.url("watch?v=uhd60.mkv"), 6);
        CHECK(picture(10000));
        CHECK(waitFor([] { return D().raw.cacheTime > 12; }));
        asked();
        fakes::toasts.clear();
        for (int i = 0; i < 6; ++i) D().judgeFrames(20);
        D().judgeFrames(0); // a good second counts against it
        for (int i = 0; i < 5; ++i) D().judgeFrames(20);
        SAME(D().bestCap, 0);
        const double at = P()->currentTime();
        finished.n = 0;
        D().judgeFrames(20);
        CHECK(P()->recovering());
        CHECK(finished.reached(1, 10000));
        CLOSE(P()->currentTime(), at + 0.5, 1);
        CHECK(asked().contains("height<=?1080"));
        SAME(int(fakes::toasts.size()), 1);
        printf("  too much: %s\n", qPrintable(fakes::toasts.value(0)));
        for (int i = 0; i < 20; ++i) D().judgeFrames(20);
        SAME(int(fakes::toasts.size()), 1); // said once
    }
    // Plain media links do not go through it.
    P()->open(web.url("red.mkv"));
    CHECK(picture());
    CHECK(asked().count("watch?v=") <= 1);
    CHECK(!asked().contains("/red.mkv"));
    f.list.clear();
    P()->open(web.url("watch?v=private"));
    CHECK(f.any(10000));
    printf("  private: %s\n", qPrintable(f.list.value(0)));
    SAME(D().refused, 0);
}

// ---------------------------------------------------------------- things that go wrong halfway

static void mishaps() {
    Stage s;
    Failures f;
    // A download that is not complete: not the end, the place is kept, nothing else starts.
    const QString part = QDir::toNativeSeparators(QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/part.mkv");
    {
        QFile whole(media("film1080.mkv")), cut(part);
        CHECK(whole.open(QIODevice::ReadOnly) && cut.open(QIODevice::WriteOnly));
        cut.write(whole.read(whole.size() / 8));
    }
    P()->open(part);
    CHECK(picture());
    CLOSE(P()->duration(), 60, 1);
    P()->setSpeed(4);
    CHECK(f.any(15000));
    printf("  cut off: %s\n", qPrintable(f.list.value(0)));
    CHECK(!P()->ended() && !P()->isPlaying() && P()->hasMedia());
    CHECK(P()->currentTime() > 2 && P()->currentTime() < 25);
    P()->setSpeed(1);

    // Track 2 of one film says nothing about another film.
    P()->open(media("film1080.mkv"));
    CHECK(picture());
    P()->setAudioTrack(2);
    CHECK(waitFor([] { return P()->audioTrack() == 2; }));
    P()->open(mine("short.mkv"));
    CHECK(picture());
    P()->open(media("film1080.mkv"));
    CHECK(picture());
    CHECK(waitFor([] { return P()->audioTrack() == 1; }, 2000));

    // Subtitles from a file survive a reload of the stream.
    BadServer web(QStringLiteral(TEST_CLIPS));
    D().backoffMs = 100;
    Count finished(&MpvPlayer::reloadFinished);
    P()->open(web.url("red.mkv"), 3);
    CHECK(picture());
    const auto before = P()->subtitleTracks().size();
    P()->addSubtitle(mine("side.srt"));
    CHECK(waitFor([&] { return P()->subtitleTracks().size() == before + 1 && P()->subtitleTrack() > 0; }));
    const int chosen = P()->subtitleTrack();
    D().recovery.position = P()->currentTime();
    D().recover("test", true);
    CHECK(finished.reached());
    CHECK(waitFor([&] { return P()->subtitleTracks().size() == before + 1 && P()->subtitleTrack() == chosen; }));

    // Subtitles make room for the controls, and come back.
    const auto at = [](double want) { return waitFor([&] { return std::abs(prop("sub-pos").toDouble() - want) < .5; }, 2000); };
    CHECK(at(90));
    P()->setSubtitleLift(.2);
    CHECK(at(83));
    S()->setSubPosition(40); // higher up anyway
    CHECK(at(40));
    S()->setSubPosition(90);
    CHECK(at(83));
    P()->setSubtitleLift(0);
    CHECK(at(90));

    // Another place chosen while a page's stream is being fetched again.
    const QString tools = QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/tools";
    QDir().mkpath(tools);
    CHECK(QFile::copy(FAKE_YTDLP, tools + "/yt-dlp.exe"));
    P()->open(web.url("watch?v=red.mkv"), 4);
    CHECK(picture(10000));
    finished.n = 0;
    S()->setStreamQuality("480");
    CHECK(waitFor([] { return D().recovery.sent && D().pendingStart < 0; }));
    P()->seek(12);
    CHECK(finished.reached(1, 10000));
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CLOSE(P()->currentTime(), 12.3, 1);

    // A server that cannot jump: the clock must not stand still afterwards.
    web.ranges = false;
    web.limit = 491000;
    web.hold = true;
    P()->open(web.url("red.mkv"));
    CHECK(picture());
    P()->seek(18);
    CHECK(waitFor([] { return !P()->isSeeking(); }, 6000));
    CHECK(P()->currentTime() < 17);

    // Digits in the address are not the server's answer.
    const auto why = PlayerUtil::explainFailure("https://host.example/v/14041.mp4", true, "loading failed",
                                                {"stream: Failed to open https://host.example/v/14041.mp4.", "ffmpeg: Connection timed out"});
    CHECK(!why.permanent && why.message.contains("too long"));
    CHECK(PlayerUtil::explainFailure("https://host.example/v/1.mp4", true, "loading failed", {"ffmpeg: HTTP error 404 Not Found"}).permanent);
    CHECK(PlayerUtil::explainFailure("https://host.example/v/1.mp4", true, "loading failed", {"curl: https://host.example/v/1.mp4 HTTP error 403"}).permanent);
    SAME(D().refused, 0);
}

// ---------------------------------------------------------------- the host's file

struct FakeRemote : RemoteFile {
    QFile file;
    std::mutex lock;
    int delay = 0;
    std::atomic<bool> stop{false}, hang{false};
    std::atomic<int> cancels{0};
    qint64 dies = -1; // gone for good beyond this byte
    explicit FakeRemote(const QString& p) : file(p) { (void)file.open(QIODevice::ReadOnly); }
    int64_t size() const override { return file.size(); }
    int64_t read(int64_t at, char* buffer, uint64_t bytes) override {
        for (int i = 0; (i < delay || hang) && !stop; ++i) Sleep(1);
        if (stop || (dies >= 0 && at >= dies)) return -1;
        std::lock_guard l(lock);
        file.seek(at);
        return file.read(buffer, qint64(std::min<uint64_t>(bytes, 65536)));
    }
    void cancel() override { stop = true; ++cancels; }
};

static void remote() {
    // A page link as the very first thing, as when the app is started with one.
    BadServer web(QStringLiteral(TEST_CLIPS));
    const QString tools = QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/tools";
    QDir().mkpath(tools);
    QFile::copy(FAKE_YTDLP, tools + "/yt-dlp.exe");
    Stage s;
    P()->open(web.url("watch?v=red.mkv"));
    CHECK(picture(10000));
    CHECK(waitFor([] { return P()->title() == "A clip from a page"; }));
    D().backoffMs = 100;
    D().stallMs = 2500;
    std::shared_ptr<FakeRemote> last;
    int opens = 0;
    std::function<void(FakeRemote&)> prepareFile = [](FakeRemote&) {};
    fakes::remote = [&](const std::string& id) -> std::shared_ptr<RemoteFile> {
        ++opens;
        if (id != "film-1") return nullptr;
        last = std::make_shared<FakeRemote>(mine("red.mkv"));
        prepareFile(*last);
        return last;
    };
    prepareFile = [](FakeRemote& r) { r.delay = 15; }; // about 4 MB/s
    P()->openRemoteFile("film-1", "Holiday & sea.mkv", 1, 4);
    CHECK(picture());
    SAME(P()->title(), QStringLiteral("Holiday & sea"));
    CHECK(MpvPlayer::isRemotePath(P()->path()));
    CLOSE(P()->currentTime(), 4.7, 0.8);
    P()->seek(15);
    CHECK(waitFor([] { return !P()->isSeeking(); }));
    CLOSE(P()->currentTime(), 15.3, 0.4); // it plays on while the answer travels
    CLOSE(P()->currentTime(), prop("time-pos").toDouble(), 0.1);
    int previews = 0;
    const auto c = QObject::connect(P(), &MpvPlayer::previewReady, P(), [&] { ++previews; });
    const int before = opens;
    P()->requestPreview(5);
    run(500);
    SAME(previews, 0);
    SAME(opens, before);
    QObject::disconnect(c);

    // The host drops out in the middle and comes back.
    prepareFile = [](FakeRemote& r) { r.dies = 500000; };
    Count started(&MpvPlayer::reloadStarted), finished(&MpvPlayer::reloadFinished);
    P()->openRemoteFile("film-1", "Holiday.mkv", 1, 9);
    CHECK(picture());
    CHECK(started.reached(1, 10000));
    prepareFile = [](FakeRemote&) {};
    CHECK(finished.reached(1, 10000));
    CHECK(waitFor([] { return P()->currentTime() > 10.5; }));

    // A read that never answers: closing must not wait for it.
    prepareFile = [](FakeRemote& r) { r.hang = true; };
    P()->openRemoteFile("film-1", "Holiday.mkv", 1, 0);
    CHECK(waitFor([&] { return last && last->hang; }));
    run(200);
    QElapsedTimer t;
    t.start();
    P()->closeMedia();
    CHECK(t.elapsed() < 100);
    CHECK(waitFor([] { return prop("idle-active") == "yes"; }, 1500));
    CHECK(last->cancels > 0);

    Failures f;
    P()->openRemoteFile("another", "Holiday.mkv", 1, 0);
    CHECK(f.any(8000));
    printf("  gone: %s\n", qPrintable(f.list.value(0)));
    SAME(D().refused, 0);
    fakes::remote = nullptr;
}

// ---------------------------------------------------------------- pictures under the seek bar

static void previews() {
    Stage s;
    QQmlEngine engine;
    MpvPlayer::create(&engine, nullptr);
    auto* provider = static_cast<QQuickImageProvider*>(engine.imageProvider("preview"));
    CHECK(provider);
    if (!provider) return;
    P()->open(media("film1080.mkv"));
    CHECK(picture());
    CHECK(!D().preview); // costs nothing until it is wanted
    QList<QPair<double, QString>> got;
    QObject::connect(P(), &MpvPlayer::previewReady, P(), [&](double t, const QString& s) { got.append({t, s}); });
    QElapsedTimer t;
    t.start();
    P()->requestPreview(30);
    CHECK(waitFor([&] { return !got.isEmpty(); }));
    printf("  first picture after %lld ms", t.elapsed());
    CHECK(got.value(0).second.startsWith("image://preview/"));
    QSize size;
    const QImage im = provider->requestImage(got.value(0).second.mid(16), &size, {});
    SAME(im.size(), QSize(384, 216));
    im.save(QString::fromLocal8Bit(qgetenv("SYNCPLAY_DATA_DIR")) + "/preview.png");
    CHECK(im.pixelColor(30, 100).red() > 150 && im.pixelColor(96, 100).green() > 150); // the bars of the clip
    double sum = 0;
    for (int i = 0; i < 10; ++i) {
        got.clear();
        t.restart();
        P()->requestPreview(3 + i * 5.3);
        CHECK(waitFor([&] { return !got.isEmpty(); }));
        sum += t.nsecsElapsed() / 1e6;
    }
    printf(", then %.0f ms each\n", sum / 10);
    got.clear();
    for (int i = 0; i < 100; ++i) P()->requestPreview(i * 0.5); // a fast hand: only the last place counts
    CHECK(waitFor([&] { return !got.isEmpty() && std::abs(got.last().first - 49.5) < 0.01; }));
    CHECK(got.size() < 60);
    got.clear();
    P()->requestPreview(30); // known already, so answered at once
    SAME(int(got.size()), 1);
    CHECK(waitFor([] { return P()->currentTime() > 0.5; }));
    S()->setSeekPreviews(false);
    P()->requestPreview(12);
    run(200);
    SAME(int(got.size()), 1);
    S()->setSeekPreviews(true);

    // Letting go of the film also lets go of its file.
    QTemporaryDir dir;
    const QString copy = dir.filePath("a.mkv");
    CHECK(QFile::copy(mine("red.mkv"), copy));
    P()->open(copy);
    CHECK(picture());
    got.clear();
    P()->requestPreview(7);
    CHECK(waitFor([&] { return !got.isEmpty(); }));
    P()->closeMedia();
    CHECK(waitFor([&] { return QFile::remove(copy); }, 3000));
    CHECK(waitFor([] { return !D().preview->alive(); }, 14000)); // and later of everything
    SAME(D().refused, 0);
}

// ---------------------------------------------------------------- an evening in fast motion

static void soak() {
    Stage s;
    BadServer web(QStringLiteral(TEST_CLIPS));
    QRandomGenerator dice(20260727);
    const QStringList films{media("film1080.mkv"), media("uhd60.mkv"), media("uhdhdr.mkv"), mine("short.mkv"), mine("red.mkv"),
                            mine("tone.m4a"), web.url("red.mkv"), web.url("short.mkv")};
    const auto memory = [] {
        PROCESS_MEMORY_COUNTERS_EX m{};
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
        return int(m.WorkingSetSize >> 20); // real memory; the driver reserves much more address space
    };
    P()->open(films[0]);
    CHECK(picture());
    int steps = 0;
    QList<int> quiet; // memory with nothing open, after each round
    const int rounds = qEnvironmentVariableIsSet("SOAK_ROUNDS") ? qEnvironmentVariableIntValue("SOAK_ROUNDS") : 3;
    const QStringList without = qEnvironmentVariable("SOAK_WITHOUT").split(u',', Qt::SkipEmptyParts); // to find a culprit
    for (int round = 0; round < rounds; ++round) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 7500) {
            ++steps;
            const int what = dice.bounded(18);
            if (without.contains(QString::number(what))) continue;
            switch (what) {
            case 0: case 1: P()->open(films[dice.bounded(films.size())]); break;
            case 2: case 3: case 4: P()->seek(dice.bounded(60.0)); break;
            case 5: for (int i = 0; i < 8; ++i) { P()->scrub(dice.bounded(20.0)); run(10); } P()->seek(5); break;
            case 6: P()->pause(); break;
            case 7: case 8: P()->play(); break;
            case 9: s.window.resize(300 + dice.bounded(1200), 200 + dice.bounded(800)); break;
            case 10: s.window.hide(); break;
            case 11: case 12: s.window.show(); break;
            case 13: P()->setSpeed(0.97 + dice.bounded(0.06)); break;
            case 14: P()->requestPreview(dice.bounded(20.0)); break;
            case 15: P()->openMany({films[dice.bounded(films.size())], films[dice.bounded(films.size())]}, dice.bounded(2)); break;
            case 16: if (dice.bounded(4)) P()->next(); else P()->closeMedia(); break;
            case 17: S()->setVideoQuality(dice.bounded(2) ? "high" : "auto"); P()->setZoom(1 + dice.bounded(0.5)); P()->stepFrame(1); break;
            }
            run(dice.bounded(140));
        }
        P()->closeMedia();
        s.window.resize(960, 540);
        s.window.show();
        run(700);
        quiet << memory();
    }
    printf("  %d actions, memory with nothing open after each round:", steps);
    for (int mb : quiet) printf(" %d", mb);
    printf(" MB\n");
    CHECK(quiet.last() < quiet[0] + 200);
    s.window.resize(960, 540);
    s.window.show();
    P()->setSpeed(1);
    P()->open(films[0]);
    CHECK(picture());
    P()->seek(20);
    CHECK(waitFor([] { return !P()->isSeeking() && P()->currentTime() > 20.5; }));
    CHECK(waitFor([&] { return s.window.grabWindow().pixelColor(30, 270).red() > 150; }));
    SAME(D().refused, 0);
}

// ---------------------------------------------------------------- ending the program at a bad moment

static int leave(const QString& when) {
    auto* s = new Stage;
    static BadServer* web = nullptr;
    if (when == "empty") run(100);
    if (when == "nowindow") { delete s; s = nullptr; P()->open(mine("red.mkv")); run(100); }
    if (when == "opening") P()->open(media("film1080.mkv"));
    if (when == "loading") { P()->open(media("uhd60.mkv")); run(60); }
    if (when == "seeking") { P()->open(media("film1080.mkv")); picture(); for (int i = 0; i < 5; ++i) P()->seek(i * 10); }
    if (when == "playing") { P()->open(media("uhd60.mkv")); picture(); }
    if (when == "preview") { P()->open(media("uhd60.mkv")); picture(); P()->requestPreview(12); }
    if (when == "stuck") { web = new BadServer(QStringLiteral(TEST_CLIPS)); web->silent = true; P()->open(web->url("red.mkv")); run(400); }
    if (when == "remote") {
        fakes::remote = [](const std::string&) { auto f = std::make_shared<FakeRemote>(mine("red.mkv")); f->hang = true; return std::shared_ptr<RemoteFile>(f); };
        P()->openRemoteFile("x", "x.mkv", 1, 0);
        run(300);
    }
    if (when == "deletefirst" || when == "deleteapp") { P()->open(media("film1080.mkv")); picture(); }
    if (when == "deletefirst") { // the player goes while the window still draws
        delete P();
        P()->open(mine("red.mkv")); // nobody may crash by asking afterwards
        P()->play(); P()->seek(3); P()->closeMedia(); P()->requestPreview(1); P()->screenshot(); S()->setVolume(50);
        CHECK(!P()->hasMedia() && !P()->isPlaying() && P()->currentTime() == 0);
        for (int i = 0; i < 20; ++i) { s->window.update(); run(10); } // repaints without a new look at the item
        s->window.resize(700, 500);
        run(200);
        delete s->film;
        s->film = new VideoItem(s->window.contentItem());
        run(200);
    }
    delete s;
    return g_failed;
}
static const QStringList kMoments{"empty", "nowindow", "opening", "loading", "seeking", "playing", "preview", "stuck", "remote", "deletefirst", "deleteapp"};

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter(printCrash);
    g_clock.start();
    const QString group = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    QTemporaryDir data;
    prepare(argc > 2 ? QString::fromLocal8Bit(argv[2]) : data.path());
    if (group.startsWith("leave:")) {
        int failed;
        {
            QGuiApplication app(argc, argv);
            std::setlocale(LC_NUMERIC, "C");
            failed = leave(group.mid(6));
        }
        if (group == "leave:deleteapp") { delete P(); P()->play(); delete P(); } // after the application, twice
        return failed;
    }
    if (group.isEmpty()) {
        QCoreApplication app(argc, argv);
        struct Job { QString name; QProcess* p; bool done = false; };
        QList<Job> jobs;
        for (const char* g : {"soak", "streams", "mishaps", "playing", "screen", "lists", "remote", "previews"}) jobs.append({QLatin1String(g), nullptr});
        for (const QString& m : kMoments) jobs.append({"leave:" + m, nullptr});
        int failed = 0, busy = 0;
        qsizetype next = 0, left = jobs.size();
        while (left) {
            for (; busy < 4 && next < jobs.size(); ++next, ++busy) {
                jobs[next].p = new QProcess(&app);
                jobs[next].p->setProcessChannelMode(QProcess::MergedChannels);
                jobs[next].p->start(app.applicationFilePath(), {jobs[next].name});
            }
            for (Job& j : jobs) {
                if (!j.p || j.done || !j.p->waitForFinished(5)) { if (!j.p || j.done || j.p->state() != QProcess::NotRunning) continue; }
                j.done = true;
                --busy;
                --left;
                const bool ok = j.p->exitStatus() == QProcess::NormalExit && j.p->exitCode() == 0;
                failed += !ok;
                const QByteArray out = j.p->readAll();
                printf("%-15s %s after %.1f s\n%s", qPrintable(j.name), ok ? "ok" : "FAILED", g_clock.elapsed() / 1000.0,
                       j.name.startsWith("leave") && ok ? "" : out.constData());
            }
            if (g_clock.elapsed() > 100000) {
                for (Job& j : jobs)
                    if (j.p && !j.done) { printf("%s did not end\n%s", qPrintable(j.name), j.p->readAll().constData()); j.p->kill(); j.p->waitForFinished(); }
                return 2;
            }
        }
        printf("%d of %lld groups failed\n", failed, jobs.size());
        return failed ? 1 : 0;
    }
    QGuiApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");
    static const QHash<QString, void (*)()> groups{{"playing", playing}, {"screen", screen}, {"lists", lists},
                                                   {"streams", streams}, {"mishaps", mishaps}, {"remote", remote}, {"previews", previews}, {"soak", soak}};
    if (!groups.contains(group)) { printf("no such group\n"); return 2; }
    groups[group]();
    printf("  %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
