// Numbers, not checks: what playing costs. player_bench [seconds] [clip ...]
#include "crash.h"
#include "harness.h"

#include <psapi.h>
#include <mpv/client.h>

static double cpuSeconds() {
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    const auto q = [](FILETIME f) { return double(quint64(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e7; };
    return q(k) + q(u);
}
static QString prop(const char* n) {
    char* x = mpv_get_property_string(MpvPlayer::instance()->mpv(), n);
    const QString r = x ? QString::fromUtf8(x) : QStringLiteral("-");
    mpv_free(x);
    return r;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter(printCrash);
    QTemporaryDir data;
    prepare(qEnvironmentVariable("BENCH_DATA", data.path()));
    QGuiApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");
    // player_bench leak <what> : the same thing again and again, and the memory after each round
    if (argc > 2 && QByteArray(argv[1]) == "leak") {
        const QByteArray what = argv[2];
        QByteArray line; // private / working set
        Stage s;
        auto* p = MpvPlayer::instance();
        const auto open = [&](const char* f) { p->open(media(f)); waitFor([&] { return p->pictureShown() && !p->isSeeking(); }, 8000); };
        for (int round = 0; round < 8; ++round) {
            for (int i = 0; i < 6; ++i) {
                if (what == "open1080") { open("film1080.mkv"); run(60); }
                if (what == "open4k") { open("uhd60.mkv"); run(60); }
                if (what == "openhdr") { open("uhdhdr.mkv"); run(60); }
                if (what == "burst") { p->open(media(i % 2 ? "film1080.mkv" : "uhd60.mkv")); run(i * 25); }
                if (what == "mixed") { open(i % 3 == 0 ? "film1080.mkv" : i % 3 == 1 ? "uhd60.mkv" : "uhdhdr.mkv"); s.window.resize(500 + (i * 53 + round * 31) % 1000, 400 + (i * 71 + round * 17) % 600); p->seek(4 + i); run(150); }
                if (what == "resize") { if (!i) open("film1080.mkv"); for (int k = 0; k < 20; ++k) { s.window.resize(500 + (k * 53 + i * 7) % 1300, 400 + (k * 31) % 600); run(12); } }
                if (what == "seek") { if (!i) open("uhd60.mkv"); for (int k = 0; k < 5; ++k) { p->seek((k * 7 + i) % 19); run(60); } }
                if (what == "hide") { if (!i) open("uhd60.mkv"); s.window.hide(); run(120); s.window.show(); run(120); }
                if (what == "preview") { if (!i) open("uhd60.mkv"); p->requestPreview(i * 3 + round * 0.1); run(150); }
                if (what == "quality") { if (!i) open("uhdhdr.mkv"); Settings::instance()->setVideoQuality(i % 2 ? "high" : "fast"); run(120); }
            }
            p->closeMedia();
            run(qEnvironmentVariableIsSet("REST") ? qEnvironmentVariableIntValue("REST") : 500);
            PROCESS_MEMORY_COUNTERS_EX mem{};
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof mem);
            line += (round ? QByteArray(", ") : what + ": ") + QByteArray::number(qulonglong(mem.PrivateUsage >> 20)) + '/' + QByteArray::number(qulonglong(mem.WorkingSetSize >> 20));
        }
        // Where it is: the C heap, or memory the graphics driver took for itself.
        size_t heaps = 0;
        HANDLE list[256];
        const DWORD n = GetProcessHeaps(256, list);
        for (DWORD i = 0; i < std::min<DWORD>(n, 256); ++i) {
            HEAP_SUMMARY h{sizeof h};
            if (HeapSummary(list[i], 0, &h)) heaps += h.cbCommitted;
        }
        printf("%s MB (private/RAM); %zu MB of it in heaps\n", line.constData(), heaps >> 20);
        return 0;
    }
    const int seconds = argc > 1 ? atoi(argv[1]) : 5;
    QStringList clips;
    for (int i = 2; i < argc; ++i) clips << QString::fromLocal8Bit(argv[i]);
    if (clips.isEmpty()) clips = {media("film1080.mkv"), media("uhd60.mkv"), media("uhdhdr.mkv")};
    Settings::instance()->setRepeatMode("one");
    if (const QString q = qEnvironmentVariable("QUALITY"); !q.isEmpty()) Settings::instance()->setVideoQuality(q);
    Stage s({1920, 1080});
    auto& d = PlayerProbe::d();
    for (const QString& clip : clips) {
        QElapsedTimer open;
        open.start();
        MpvPlayer::instance()->open(clip);
        if (!waitFor([] { return MpvPlayer::instance()->pictureShown(); }, 10000)) { printf("%s: no picture\n", qPrintable(clip)); continue; }
        const qint64 first = open.elapsed();
        for (const QString& o : qEnvironmentVariable("SET").split(u';', Qt::SkipEmptyParts)) // try an mpv option
            mpv_set_property_string(MpvPlayer::instance()->mpv(), o.section(u'=', 0, 0).toUtf8(), o.section(u'=', 1).toUtf8());
        run(2500);
        auto& m = d.surface->meter;
        m.cpuUs = m.gpuUs = m.gpuFrames = m.worstUs = 0;
        const quint64 frames = d.surface->drawn();
        const int drops = prop("frame-drop-count").toInt() + prop("decoder-frame-drop-count").toInt();
        const double cpu = cpuSeconds();
        run(seconds * 1000);
        const double used = cpuSeconds() - cpu;
        const double n = double(d.surface->drawn() - frames);
        PROCESS_MEMORY_COUNTERS_EX mem{};
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof mem);
        printf("%-13s first picture %4lld ms | %s, quality %d | %.1f fps drawn | CPU %.1f%% of one core | render call %.2f ms, worst %.2f | GPU %.2f ms | dropped %d | RAM %zu MB (private %zu) | A/V %s\n",
               qPrintable(QFileInfo(clip).fileName()), first, qPrintable(prop("hwdec-current")), d.quality, n / seconds, used / seconds * 100,
               m.cpuUs / 1000.0 / std::max(1.0, n), m.worstUs / 1000.0, m.gpuUs / 1000.0 / std::max<qint64>(1, m.gpuFrames),
               prop("frame-drop-count").toInt() + prop("decoder-frame-drop-count").toInt() - drops, mem.WorkingSetSize >> 20, mem.PrivateUsage >> 20,
               qPrintable(prop("avsync")));
    }
    MpvPlayer::instance()->pause();
    run(500);
    const double cpu = cpuSeconds();
    const quint64 f = d.surface->drawn();
    run(2000);
    printf("paused: CPU %.2f%% of one core, %llu frames drawn\n", (cpuSeconds() - cpu) / 2 * 100, d.surface->drawn() - f);
    MpvPlayer::instance()->play();
    run(300);
    // The window changes size every frame, as when an edge is dragged.
    for (const QString& clip : clips) {
        MpvPlayer::instance()->open(clip);
        waitFor([] { return MpvPlayer::instance()->pictureShown(); }, 10000);
        run(300);
        auto& m = d.surface->meter;
        m.resizes = m.resizeUs = m.worstResizeUs = 0;
        const int drops = prop("frame-drop-count").toInt();
        QElapsedTimer t;
        t.start();
        int steps = 0;
        double worst = 0;
        while (t.elapsed() < 3000) {
            const double p = (std::sin(t.elapsed() / 1000.0 * 3) + 1) / 2;
            QElapsedTimer one;
            one.start();
            s.window.resize(960 + int(p * 960), 540 + int(p * 540));
            QCoreApplication::processEvents(QEventLoop::AllEvents, 4);
            worst = std::max(worst, one.nsecsElapsed() / 1e6);
            QThread::msleep(2);
            ++steps;
        }
        printf("%-13s resize storm: %d steps, %lld drawn sizes, %.2f ms each, worst %.2f ms, GUI thread worst %.1f ms, dropped %d\n",
               qPrintable(QFileInfo(clip).fileName()), steps, m.resizes.load(), m.resizeUs / 1000.0 / std::max<qint64>(1, m.resizes),
               m.worstResizeUs / 1000.0, worst, prop("frame-drop-count").toInt() - drops);
    }
    return 0;
}
