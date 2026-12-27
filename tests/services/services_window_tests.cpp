// The real window: frame, edges, snap button, maximise, fullscreen, place on screen.
// Most of it runs on a desktop of its own that is never switched to, so nothing appears, nothing
// takes the focus and the owner's windows are not touched. The program starts itself there. One part
// runs on the normal desktop, outside all screens.
#include <QtTest>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <clocale>
#include <windows.h>

#include "App.h"
#include "FileDialogs.h"
#include "NativeWindow.h"
#include "Settings.h"
#include "WindowMath.h"
#include "run_tests.h"

static const char* kQml = R"(
import QtQuick
Window {
    id: win
    width: 900; height: 600; color: "#203040"
    property int maxClicks: 0
    property alias popup: cover.visible
    Rectangle {
        id: bar
        objectName: "bar"; width: parent.width; height: 48; color: "#304050"
        Text { x: 20; y: 10; text: "Title" }
        MouseArea { objectName: "min"; x: 700; width: 46; height: 48; onClicked: win.showMinimized() }
        Item { objectName: "max"; x: 746; width: 46; height: 48
               property bool hovered: hover.hovered
               HoverHandler { id: hover }
               TapHandler { onTapped: win.maxClicks++ } }
        MouseArea { objectName: "close"; x: 792; width: 46; height: 48 }
    }
    Rectangle { y: 500; width: 40; height: 40; color: "white"
                NumberAnimation on x { from: 0; to: 800; duration: 2000; loops: Animation.Infinite } }
    Rectangle { id: cover; visible: false; x: 100; width: 700; height: 200; MouseArea { anchors.fill: parent } }
})";

class WindowTests : public QObject {
    Q_OBJECT
public:
    bool second = false; // the second start, with the settings of the first
    bool third = false;  // the third, left maximised by the second

private:
    QQmlEngine m_engine;
    std::unique_ptr<QObject> m_root;
    QQuickWindow* m_win = nullptr;
    HWND m_hwnd = nullptr;
    std::atomic<int> m_frames{0};

    // The moving square keeps being drawn, not just one more frame.
    bool draws() {
        const int from = m_frames;
        return QTest::qWaitFor([&] { return m_frames - from >= 8; }, 1500);
    }
    bool layered() const { return GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) & WS_EX_LAYERED; }

    static RECT windowRect(HWND h) { RECT r{}; GetWindowRect(h, &r); return r; }
    static RECT clientRect(HWND h) {
        RECT r{};
        GetClientRect(h, &r);
        MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&r), 2);
        return r;
    }
    static MONITORINFO monitor(HWND h) {
        MONITORINFO i{sizeof(i)};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &i);
        return i;
    }
    static QString text(const RECT& r) { return QStringLiteral("%1,%2,%3,%4").arg(r.left).arg(r.top).arg(r.right).arg(r.bottom); }
    POINT at(double x, double y) const { // QML position to the screen
        const double dpr = m_win->effectiveDevicePixelRatio();
        POINT p{LONG(x * dpr), LONG(y * dpr)};
        ClientToScreen(m_hwnd, &p);
        return p;
    }
    int hit(POINT p) const { return int(SendMessageW(m_hwnd, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y))); }
    int hit(double x, double y) const { return hit(at(x, y)); }

private slots:
    void initTestCase() {
        Settings::instance()->load();
        NativeWindow& native = NativeWindow::instance();
        native.watchForWindow();
        QQmlComponent c(&m_engine);
        c.setData(kQml, QUrl("qrc:/Window.qml"));
        m_root.reset(c.create());
        QVERIFY2(m_root, qPrintable(c.errorString()));
        m_win = qobject_cast<QQuickWindow*>(m_root.get());
        QVERIFY(m_win);
        const auto item = [&](const char* name) { return m_win->findChild<QQuickItem*>(name); };
        QVERIFY(item("bar") && item("min") && item("max") && item("close"));
        App::instance()->setTitleBar(item("bar"));
        App::instance()->setCaptionButtons(item("min"), item("max"), item("close"));
        bool wasShown = true;
        connect(m_win, &QQuickWindow::afterRendering, this, [&] { wasShown = native.shown(); },
                static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
        connect(m_win, &QQuickWindow::frameSwapped, this, [this] { ++m_frames; }, Qt::DirectConnection);
        App::instance()->attachWindow(m_win);
        m_win->show();
        QTRY_VERIFY(native.shown());
        QVERIFY(!wasShown); // hidden while the first frame was drawn
        m_hwnd = native.hwnd();
        QVERIFY(m_hwnd && IsWindowVisible(m_hwnd));
        QVERIFY(!layered());
        QVERIFY(draws());
    }

    void startsMaximised() {
        if (!third)
            QSKIP("only the third start");
        const auto saved = WindowMath::decode(Settings::instance()->windowState());
        QVERIFY(saved && saved->maximised);
        QVERIFY(IsZoomed(m_hwnd) && App::instance()->maximised());
        QCOMPARE(text(clientRect(m_hwnd)), text(monitor(m_hwnd).rcWork));
        App::instance()->toggleMaximised();
        QTRY_COMPARE(text(windowRect(m_hwnd)), text(saved->normal));
        QVERIFY(draws());
    }

    void comesBackWhereItWas() {
        if (!second)
            QSKIP("only the second start");
        const auto saved = WindowMath::decode(Settings::instance()->windowState());
        QVERIFY(saved);
        QCOMPARE(text(windowRect(m_hwnd)), text(saved->normal));
        QVERIFY(!App::instance()->maximised());
    }

    void frame() {
        if (second || third)
            QSKIP("only the first start");
        const RECT w = windowRect(m_hwnd), c = clientRect(m_hwnd);
        const int f = NativeWindow::frameThickness(m_hwnd);
        QVERIFY(GetWindowLongPtrW(m_hwnd, GWL_STYLE) & WS_THICKFRAME); // still a real frame: snap, shadow, edges
        QCOMPARE(c.top, w.top); // no caption
        QCOMPARE(c.left - w.left, LONG(f));
        QCOMPARE(w.right - c.right, LONG(f));
        QCOMPARE(w.bottom - c.bottom, LONG(f));
        QCOMPARE(qRound(m_win->width() * m_win->effectiveDevicePixelRatio()), int(c.right - c.left));
        QCOMPARE(qRound(m_win->height() * m_win->effectiveDevicePixelRatio()), int(c.bottom - c.top));
        QCOMPARE(m_win->size(), QSize(900, 600)); // as the QML says
        const RECT work = monitor(m_hwnd).rcWork; // first run: centred
        QVERIFY(qAbs((w.left - work.left) - (work.right - w.right)) <= 2);
    }

    void hitTests() {
        QCOMPARE(hit(300, 30), HTCAPTION);
        QCOMPARE(hit(30, 20), HTCAPTION); // the title text is part of the bar
        QCOMPARE(hit(720, 30), HTCLIENT);
        QCOMPARE(hit(770, 30), HTMAXBUTTON);
        QCOMPARE(hit(800, 30), HTCLIENT);
        QCOMPARE(hit(300, 300), HTCLIENT);
        QCOMPARE(hit(300, 1), HTTOP);
        const RECT w = windowRect(m_hwnd);
        QCOMPARE(hit(POINT{w.left + 2, w.top + 200}), HTLEFT);
        QCOMPARE(hit(POINT{w.right - 2, w.top + 200}), HTRIGHT);
        QCOMPARE(hit(POINT{w.left + 200, w.bottom - 2}), HTBOTTOM);
        QCOMPARE(hit(POINT{w.right - 2, w.bottom - 2}), HTBOTTOMRIGHT);
        // A dialog over the bar takes the pointer.
        m_win->setProperty("popup", true);
        QCOMPARE(hit(300, 30), HTCLIENT);
        QCOMPARE(hit(770, 30), HTCLIENT);
        m_win->setProperty("popup", false);
        QCOMPARE(hit(770, 30), HTMAXBUTTON);
    }

    void maximiseButton() {
        const POINT p = at(770, 30);
        const LPARAM l = MAKELPARAM(p.x, p.y);
        QQuickItem* max = App::instance()->maxButton();
        SendMessageW(m_hwnd, WM_NCMOUSEMOVE, HTMAXBUTTON, l);
        QTRY_VERIFY(max->property("hovered").toBool());
        POINT c = p;
        ScreenToClient(m_hwnd, &c);
        for (int n = 1; n <= 2; ++n) { // a fast second click arrives as a double click
            SendMessageW(m_hwnd, n == 1 ? WM_NCLBUTTONDOWN : WM_NCLBUTTONDBLCLK, HTMAXBUTTON, l);
            SendMessageW(m_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(c.x, c.y));
            QTRY_COMPARE(m_win->property("maxClicks").toInt(), n);
        }
        // Pressed, moved away, released: no click.
        SendMessageW(m_hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON, l);
        SendMessageW(m_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(50, 300));
        QTest::qWait(50);
        QCOMPARE(m_win->property("maxClicks").toInt(), 2);
    }

    void maximise() {
        App* app = App::instance();
        const RECT before = windowRect(m_hwnd);
        QSignalSpy changed(app, &App::maximisedChanged);
        for (int round = 0; round < 3; ++round) {
            app->toggleMaximised();
            QTRY_VERIFY(app->maximised() && IsZoomed(m_hwnd));
            QCOMPARE(text(clientRect(m_hwnd)), text(monitor(m_hwnd).rcWork)); // nothing cut off, nothing over the taskbar
            QCOMPARE(hit(300, 0), HTCAPTION); // no resize edge up there
            QCOMPARE(hit(770, 0), HTMAXBUTTON);
            app->toggleMaximised();
            QTRY_VERIFY(!app->maximised() && !IsZoomed(m_hwnd));
            QCOMPARE(text(windowRect(m_hwnd)), text(before));
        }
        QCOMPARE(changed.count(), 6);
    }

    void fullscreen() {
        App* app = App::instance();
        const RECT before = windowRect(m_hwnd);
        QSignalSpy full(app, &App::fullscreenChanged), max(app, &App::maximisedChanged);
        for (int round = 0; round < 3; ++round) {
            app->setFullscreen(true);
            QVERIFY(app->fullscreen());
            QTRY_COMPARE(text(clientRect(m_hwnd)), text(monitor(m_hwnd).rcMonitor));
            QCOMPARE(hit(300, 0), HTCLIENT); // a film has no title bar
            app->setFullscreen(false);
            QTRY_COMPARE(text(windowRect(m_hwnd)), text(before));
            QCOMPARE(hit(300, 30), HTCAPTION);
        }
        QCOMPARE(full.count(), 6);
        QCOMPARE(max.count(), 0);
        // From maximised and back to maximised, and then still back to the same normal place.
        app->toggleMaximised();
        QTRY_VERIFY(IsZoomed(m_hwnd));
        app->setFullscreen(true);
        QTRY_COMPARE(text(clientRect(m_hwnd)), text(monitor(m_hwnd).rcMonitor));
        app->setFullscreen(false);
        QTRY_COMPARE(text(clientRect(m_hwnd)), text(monitor(m_hwnd).rcWork));
        QVERIFY(app->maximised());
        app->toggleMaximised();
        QTRY_COMPARE(text(windowRect(m_hwnd)), text(before));
    }

    void onTop() {
        const auto topmost = [this] { return (GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
        QVERIFY(!topmost());
        Settings::instance()->setKeepOnTop(true);
        QVERIFY(topmost());
        App::instance()->setFullscreen(true);
        App::instance()->setFullscreen(false);
        QTRY_VERIFY(topmost());
        Settings::instance()->setKeepOnTop(false);
        QVERIFY(!topmost());
    }

    void minimise() {
        const RECT before = windowRect(m_hwnd);
        m_win->showMinimized();
        QTRY_VERIFY(IsIconic(m_hwnd));
        NativeWindow::instance().saveState(); // closed while minimised: not the place (-32000)
        const auto saved = WindowMath::decode(Settings::instance()->windowState());
        QVERIFY(saved);
        QCOMPARE(text(saved->normal), text(before));
        ShowWindow(m_hwnd, SW_RESTORE);
        QTRY_COMPARE(text(windowRect(m_hwnd)), text(before));
    }

    void keepsDrawing() {
        const RECT r = windowRect(m_hwnd);
        for (int i = 1; i <= 5; ++i) {
            SetWindowPos(m_hwnd, nullptr, r.left, r.top, r.right - r.left + i * 13, r.bottom - r.top - i * 9, SWP_NOZORDER | SWP_NOACTIVATE);
            QTest::qWait(16);
        }
        QVERIFY(draws());
        SetWindowPos(m_hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        QVERIFY(draws());
        m_win->showMinimized();
        QTRY_VERIFY(IsIconic(m_hwnd));
        ShowWindow(m_hwnd, SW_RESTORE);
        QVERIFY(draws());
        App::instance()->toggleMaximised();
        QTRY_VERIFY(IsZoomed(m_hwnd));
        QVERIFY(draws());
        App::instance()->setFullscreen(true);
        QVERIFY(draws());
        App::instance()->setFullscreen(false);
        QVERIFY(draws());
        App::instance()->toggleMaximised();
        QTRY_VERIFY(!IsZoomed(m_hwnd));
        QVERIFY(draws());
        QVERIFY(!layered());
    }

    // The film goes on while the native dialog is open. Cancelled, so Windows remembers nothing of it.
    void fileDialog() {
        if (second || third)
            QSKIP("only the first start");
        bool picked = false;
        FileDialogs::Request r;
        r.title = "SyncPlay test dialog";
        r.filters = {{"All files", "*.*"}};
        FileDialogs::open(m_hwnd, r, [&](const QStringList&) { picked = true; });
        const auto dialog = [this] {
            struct Search { HWND owner, found; } search{m_hwnd, nullptr};
            EnumWindows([](HWND h, LPARAM l) -> BOOL {
                auto* s = reinterpret_cast<Search*>(l);
                wchar_t name[64]{};
                GetClassNameW(h, name, 64);
                if (wcscmp(name, L"#32770") == 0 && GetWindow(h, GW_OWNER) == s->owner && IsWindowVisible(h))
                    s->found = h;
                return !s->found;
            }, reinterpret_cast<LPARAM>(&search));
            return search.found;
        };
        QTRY_VERIFY_WITH_TIMEOUT(dialog(), 8000);
        QVERIFY(draws());
        QVERIFY(!IsWindowEnabled(m_hwnd)); // a real modal dialog: the window behind it takes no clicks
        PostMessageW(dialog(), WM_COMMAND, IDCANCEL, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!dialog(), 5000);
        QTRY_VERIFY(IsWindowEnabled(m_hwnd));
        QTest::qWait(50);
        QVERIFY(!picked);
        QVERIFY(draws());
    }

    void savesItsPlace() {
        if (third)
            return;
        if (second) { // closed maximised
            App::instance()->toggleMaximised();
            QTRY_VERIFY(IsZoomed(m_hwnd));
            NativeWindow::instance().saveState();
            Settings::instance()->save();
            return;
        }
        const RECT work = monitor(m_hwnd).rcWork;
        SetWindowPos(m_hwnd, nullptr, work.left + 40, work.top + 30, 820, 560, SWP_NOZORDER | SWP_NOACTIVATE);
        QTRY_COMPARE(int(windowRect(m_hwnd).left), int(work.left + 40));
        NativeWindow::instance().saveState();
        Settings::instance()->save();
    }

    void cleanupTestCase() { m_root.reset(); }
};

// The same start on the owner's desktop, the way every test run of the app does it: outside all
// screens, without focus or taskbar button. Windows treats hidden windows differently there than on
// a desktop of their own, and once the app drew nothing for four seconds because of that.
class NormalDesktopTests : public QObject {
    Q_OBJECT
private slots:
    void drawsFromTheStart() {
        QElapsedTimer time;
        time.start();
        Settings::instance()->load();
        NativeWindow& native = NativeWindow::instance();
        native.watchForWindow();
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData(kQml, QUrl("qrc:/Window.qml"));
        std::unique_ptr<QObject> root(c.create());
        auto* win = qobject_cast<QQuickWindow*>(root.get());
        QVERIFY2(win, qPrintable(c.errorString()));
        QSignalSpy active(win, &QWindow::activeChanged);
        std::atomic<int> frames{0};
        std::atomic<qint64> first{-1};
        connect(win, &QQuickWindow::frameSwapped, win, [&] { if (!frames++) first = time.elapsed(); }, Qt::DirectConnection);
        App::instance()->attachWindow(win);
        win->show();
        QTRY_VERIFY_WITH_TIMEOUT(frames > 0 && native.shown(), 1500);
        qInfo("first frame after %lld ms", first.load());
        QVERIFY(first <= 1500);

        const HWND h = native.hwnd();
        const auto unseen = [&] {
            RECT r{}, all{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN)}, both;
            all.right = all.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
            all.bottom = all.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
            GetWindowRect(h, &r);
            const LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
            return !IntersectRect(&both, &r, &all) && (ex & WS_EX_TOOLWINDOW) && (ex & WS_EX_NOACTIVATE) && GetForegroundWindow() != h;
        };
        QVERIFY(IsWindowVisible(h) && unseen());
        QCOMPARE(win->size(), QSize(900, 600));
        const int before = frames;
        QTest::qWait(1000);
        qInfo("%d frames in the next second", frames - before);
        QVERIFY(frames - before >= 20);
        App::instance()->toggleMaximised(); // nothing the app does may bring it on screen
        QTest::qWait(100);
        QVERIFY(unseen());
        App::instance()->setFullscreen(true);
        App::instance()->setFullscreen(false);
        win->raise();
        win->requestActivate();
        native.bringToFront();
        QTest::qWait(100);
        QVERIFY(unseen());
        QCOMPARE(active.count(), 0);
        QCOMPARE(QGuiApplication::focusWindow(), nullptr);
        const int late = frames;
        QTest::qWait(300);
        QVERIFY(frames - late >= 5);
    }
};

// Starts this program again, on a hidden desktop if wanted, and passes its output on.
static int child(const wchar_t* argument, bool hiddenDesktop) {
    const std::wstring name = L"SyncPlayTest-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = hiddenDesktop ? CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr) : nullptr;
    if (hiddenDesktop && !desktop)
        return 97;
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    CreatePipe(&read, &write, &inherit, 0);
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(exe) + L"\" " + argument;
    STARTUPINFOW si{sizeof(si)};
    si.lpDesktop = desktop ? const_cast<wchar_t*>(name.c_str()) : nullptr;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = write;
    PROCESS_INFORMATION pi{};
    // The job ends the child with us, whatever happens.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    DWORD code = 98;
    if (CreateProcessW(exe, command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(write);
        std::thread([p = pi.hProcess] { // a child that hangs
            if (WaitForSingleObject(p, 25000) == WAIT_TIMEOUT)
                TerminateProcess(p, 99);
        }).detach();
        char buffer[4096];
        for (DWORD got = 0; ReadFile(read, buffer, sizeof(buffer), &got, nullptr) && got;)
            std::fwrite(buffer, 1, got, stdout);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
    }
    std::fflush(stdout);
    if (desktop)
        CloseDesktop(desktop);
    return int(code);
}

int main(int argc, char** argv) {
    qputenv("SYNCPLAY_TEST", "1");
    const QByteArray part = argc > 1 ? argv[1] : "";
    if (part != "--first" && part != "--second" && part != "--third" && part != "--normal") {
        QTemporaryDir data;
        qputenv("SYNCPLAY_DATA_DIR", data.path().toUtf8());
        int result = 0;
        for (const wchar_t* start : {L"--first", L"--second", L"--third"})
            if (!result)
                result = child(start, true);
        const int normal = child(L"--normal", false);
        return result ? result : normal;
    }
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QGuiApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    std::setlocale(LC_NUMERIC, "C");
    WindowTests t;
    NormalDesktopTests normal;
    t.second = part == "--second";
    t.third = part == "--third";
    const int result = runTests(part == "--normal" ? static_cast<QObject*>(&normal) : &t, {app.arguments().first()});
    TerminateProcess(GetCurrentProcess(), UINT(result));
    return result;
}

#include "services_window_tests.moc"
