#include "NativeWindow.h"

#include <QGuiApplication>
#include <QTimer>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <private/qquickitem_p.h>
#include <private/qquickpointerhandler_p.h>
#include <qpa/qwindowsysteminterface.h>

#include "App.h"
#include "Settings.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")

using namespace WindowMath;

namespace {
constexpr UINT_PTR kSubclass = 0x53503201;

void setDwm(HWND h, DWORD attribute, DWORD value) { DwmSetWindowAttribute(h, attribute, &value, sizeof(value)); }

// Tests of the window itself run on a desktop of their own, which is never shown. Only there may
// a test behave like the real app; everywhere else it stays out of sight.
bool onPrivateDesktop() {
    wchar_t name[64]{};
    return GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, name, sizeof(name) - 2, nullptr) &&
           wcsncmp(name, L"SyncPlayTest-", 13) == 0;
}

bool framed(HWND h) { return GetWindowLongPtrW(h, GWL_STYLE) & WS_THICKFRAME; }

// Does this item want the click itself, or is it only decoration on the title bar?
bool takesMouse(QQuickItem* item) {
    if (!item->isEnabled())
        return false;
    // Every Text accepts clicks, for links it might contain; a title should still drag the window.
    if (item->acceptedMouseButtons() != Qt::NoButton && !item->inherits("QQuickText"))
        return true;
    const auto* p = QQuickItemPrivate::get(item);
    if (!p->hasPointerHandlers())
        return false;
    for (const QObject* h : p->extra->pointerHandlers)
        if (!h->inherits("QQuickHoverHandler") && !h->inherits("QQuickWheelHandler"))
            return true;
    return false;
}

// The topmost item at a point that takes the mouse, or `bar` when nothing above it does.
QQuickItem* topmost(QQuickItem* item, QPointF scene, QQuickItem* bar) {
    if (!item->isVisible() || item->opacity() < 0.05)
        return nullptr;
    const bool inside = item->contains(item->mapFromScene(scene));
    if (!inside && item->clip())
        return nullptr;
    const QList<QQuickItem*> children = QQuickItemPrivate::get(item)->paintOrderChildItems();
    for (auto it = children.crbegin(); it != children.crend(); ++it)
        if (QQuickItem* hit = topmost(*it, scene, bar))
            return hit;
    return inside && (item == bar || takesMouse(item)) ? item : nullptr;
}

bool covers(const QQuickItem* item, QPointF scene) {
    return item && item->isVisible() && item->contains(item->mapFromScene(scene));
}
} // namespace

NativeWindow& NativeWindow::instance() {
    static auto* w = new NativeWindow;
    return *w;
}

int NativeWindow::frameThickness(HWND hwnd) {
    const UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

QList<Monitor> NativeWindow::monitors() {
    QList<Monitor> list;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM out) -> BOOL {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(m, &info))
            return TRUE;
        Monitor item;
        item.work = info.rcWork;
        item.primary = info.dwFlags & MONITORINFOF_PRIMARY;
        // GetDpiForMonitor needs shcore; the DPI awareness of this process makes this one exact.
        UINT x = 96, y = 96;
        static const auto dpiFor = reinterpret_cast<HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*)>(
            GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor"));
        if (dpiFor)
            dpiFor(m, 0, &x, &y);
        item.dpi = int(x);
        reinterpret_cast<QList<Monitor>*>(out)->append(item);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&list));
    return list;
}

void NativeWindow::watchForWindow() {
    m_test = Settings::testMode() && !onPrivateDesktop();
    if (m_test) // whatever the interface asks for, a test never takes the focus from the user
        SetWindowsHookExW(WH_CBT, [](int code, WPARAM w, LPARAM l) -> LRESULT {
            return code == HCBT_ACTIVATE || code == HCBT_SETFOCUS ? 1 : CallNextHookEx(nullptr, code, w, l);
        }, nullptr, GetCurrentThreadId());
    qApp->installEventFilter(this);
}

bool NativeWindow::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::PlatformSurface && !m_window &&
        static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
        if (auto* w = qobject_cast<QQuickWindow*>(o)) {
            qApp->removeEventFilter(this);
            adopt(w);
        }
    }
    return false;
}

void NativeWindow::adopt(QQuickWindow* w) {
    m_window = w;
    m_hwnd = reinterpret_cast<HWND>(w->winId());
    m_wanted = w->size(); // before the frame changes below
    if (m_test) {
        // Never on screen, never focused, no taskbar button.
        w->setProperty("_q_showWithoutActivating", true);
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE,
                          (GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) & ~WS_EX_APPWINDOW);
    }
    // Rendering, but not visible, until the first frame is there: a slow start (cold disk, antivirus,
    // driver) otherwise shows an empty white window. Windows sends no WM_PAINT to a cloaked or
    // off-screen window, and Qt draws nothing before the first one, except for layered windows.
    SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
    SetLayeredWindowAttributes(m_hwnd, 0, 255, LWA_ALPHA);
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    setDwm(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, TRUE);
    setDwm(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND);
    setDwm(m_hwnd, DWMWA_BORDER_COLOR, DWMWA_COLOR_NONE);
    SetWindowSubclass(m_hwnd, proc, kSubclass, 0);
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    place();

    // The first frame ends the layered style, which would keep films off the direct path to the
    // screen; the next one is drawn without it and is the first anybody sees.
    constexpr auto once = static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection);
    connect(w, &QQuickWindow::frameSwapped, this, [this] {
        if (!m_window)
            return;
        dropLayered();
        connect(m_window, &QQuickWindow::frameSwapped, this, [this] { reveal(); }, once);
        m_window->update();
    }, once);
    // Whatever goes wrong with drawing, a running app must not stay invisible. Counted from when
    // the interface is loaded and drawing can begin.
    QTimer::singleShot(0, this, [this] { QTimer::singleShot(1000, this, [this] { reveal(); }); });
}

void NativeWindow::place() {
    // The size in QML is that of the picture; Windows counts its invisible borders too.
    const int border = framed(m_hwnd) ? frameThickness(m_hwnd) : 0;
    const QSize inner = m_wanted * m_window->devicePixelRatio();
    const int outerWidth = inner.width() + 2 * border, outerHeight = inner.height() + border;
    if (m_test) {
        SetWindowPos(m_hwnd, nullptr, -8000, -8000, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    const QList<Monitor> all = monitors();
    RECT now{};
    GetWindowRect(m_hwnd, &now);
    const int dpi = int(GetDpiForWindow(m_hwnd));
    RECT target;
    bool maximised = false; // not m_wasMaximised: that follows the window, which moves below
    if (const auto saved = decode(Settings::instance()->windowState())) {
        target = WindowMath::place(*saved, all);
        maximised = saved->maximised;
    } else {
        // First run: the size from QML, centred, but never filling a small screen.
        Monitor main = all.isEmpty() ? Monitor{now, dpi, true} : all.first();
        for (const Monitor& m : all)
            if (m.primary)
                main = m;
        const int w = MulDiv(outerWidth, main.dpi, dpi), h = MulDiv(outerHeight, main.dpi, dpi);
        target = centred(std::min(w, width(main.work) * 92 / 100), std::min(h, height(main.work) * 92 / 100), main);
    }
    // Twice: moving to a screen with other scaling makes Windows resize the window.
    for (int i = 0; i < 2; ++i)
        SetWindowPos(m_hwnd, nullptr, target.left, target.top, width(target), height(target),
                     SWP_NOZORDER | SWP_NOACTIVATE);
    m_place = {target, int(GetDpiForWindow(m_hwnd)), maximised};
    if (maximised)
        m_window->setWindowStates(Qt::WindowMaximized);
}

// Test windows stay layered: off-screen it is the only thing that keeps Qt drawing when the window
// is minimised and restored.
void NativeWindow::dropLayered() {
    if (m_hwnd && !m_test)
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) & ~WS_EX_LAYERED);
}

void NativeWindow::reveal() {
    if (m_shown || !m_hwnd)
        return;
    m_shown = true;
    dropLayered();
    BOOL cloak = FALSE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    if (onShown)
        onShown();
}

void NativeWindow::rememberPlace() {
    if (m_test || !m_shown || m_fullscreen || !IsWindowVisible(m_hwnd) || IsIconic(m_hwnd))
        return;
    m_place.maximised = IsZoomed(m_hwnd);
    if (!m_place.maximised) {
        GetWindowRect(m_hwnd, &m_place.normal);
        m_place.dpi = int(GetDpiForWindow(m_hwnd));
        return;
    }
    // Win+Shift+arrow takes a maximised window to the next screen without making it normal first.
    const auto screenOf = [](HMONITOR m) {
        MONITORINFO info{sizeof(info)};
        GetMonitorInfoW(m, &info);
        return info.rcWork;
    };
    const HMONITOR here = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
    const HMONITOR before = MonitorFromRect(&m_place.normal, MONITOR_DEFAULTTONEAREST);
    if (here != before)
        m_place = WindowMath::moved(m_place, {screenOf(before), m_place.dpi}, {screenOf(here), int(GetDpiForWindow(m_hwnd))});
}

void NativeWindow::saveState() {
    if (m_test || !m_shown)
        return;
    if (m_hwnd) // Qt destroys the window when it closes; the last place is already known then
        rememberPlace();
    Settings::instance()->setWindowState(encode(m_place));
}

void NativeWindow::setFullscreen(bool on) {
    if (on == m_fullscreen || !m_window)
        return;
    rememberPlace();
    m_fullscreen = on;
    if (!m_test) {
        // Without this Windows plays its restore animation in the middle of the switch.
        setDwm(m_hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, TRUE);
        setDwm(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, on ? DWMWCP_DONOTROUND : DWMWCP_ROUND);
        m_window->setWindowStates(on              ? Qt::WindowFullScreen
                                  : m_place.maximised ? Qt::WindowMaximized
                                                      : Qt::WindowNoState);
        setAlwaysOnTop(m_onTop);
        setDwm(m_hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, FALSE);
    }
    if (onFullscreenChanged)
        onFullscreenChanged();
}

void NativeWindow::setAlwaysOnTop(bool on) {
    m_onTop = on;
    if (m_hwnd && !m_test)
        SetWindowPos(m_hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void NativeWindow::bringToFront() {
    if (!m_hwnd || m_test)
        return;
    if (IsIconic(m_hwnd))
        ShowWindow(m_hwnd, SW_RESTORE);
    SetForegroundWindow(m_hwnd);
}

Under NativeWindow::under(QPointF scene) const {
    const App* app = App::instance();
    if (covers(app->maxButton(), scene) &&
        topmost(m_window->contentItem(), scene, app->maxButton()) == app->maxButton())
        return Under::MaxButton;
    if (!covers(app->titleBar(), scene))
        return Under::Nothing;
    QQuickItem* hit = topmost(m_window->contentItem(), scene, app->titleBar());
    return hit == app->titleBar() ? Under::TitleBar : Under::Control;
}

int NativeWindow::hitTest(POINT screen) const {
    POINT p = screen;
    ScreenToClient(m_hwnd, &p);
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const bool canResize = framed(m_hwnd) && !IsZoomed(m_hwnd);
    return WindowMath::hitTest(p, client.right, canResize ? frameThickness(m_hwnd) : 0,
                               m_fullscreen ? Under::Nothing
                                            : under(QPointF(p.x, p.y) / m_window->effectiveDevicePixelRatio()));
}

void NativeWindow::sendMouse(QEvent::Type type, POINT screen, Qt::MouseButtons down, Qt::MouseButton button) {
    POINT p = screen;
    ScreenToClient(m_hwnd, &p);
    QWindowSystemInterface::handleMouseEvent(m_window, QPointF(p.x, p.y), QPointF(screen.x, screen.y), down, button, type);
}

LRESULT CALLBACK NativeWindow::proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    NativeWindow& self = instance();
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, proc, id);
        self.m_hwnd = nullptr;
        self.m_window = nullptr;
        return DefSubclassProc(h, msg, wp, lp);
    }
    return self.m_window && h == self.m_hwnd ? self.handle(msg, wp, lp) : DefSubclassProc(h, msg, wp, lp);
}

LRESULT NativeWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
    const POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    switch (msg) {
    case WM_NCCALCSIZE: {
        // Windows keeps the frame it needs for shadow, snapping and the resize edges outside the
        // picture; only the caption goes away.
        RECT* r = wp ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0] : reinterpret_cast<RECT*>(lp);
        const LONG top = r->top;
        const LRESULT result = DefWindowProcW(m_hwnd, msg, wp, lp);
        if (result != 0 || !framed(m_hwnd))
            return result;
        r->top = top;
        if (IsZoomed(m_hwnd)) {
            // A maximised window hangs over the screen by its frame.
            r->top += frameThickness(m_hwnd);
            // Leave a line for a taskbar that hides itself, or it can never be called back.
            APPBARDATA bar{sizeof(bar)};
            if (SHAppBarMessage(ABM_GETSTATE, &bar) & ABS_AUTOHIDE) {
                MONITORINFO info{sizeof(info)};
                GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &info);
                const auto hiding = [&](UINT edge) {
                    APPBARDATA d{sizeof(d)};
                    d.uEdge = edge;
                    d.rc = info.rcMonitor;
                    return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &d) != 0;
                };
                r->top += hiding(ABE_TOP) ? 2 : 0;
                r->bottom -= hiding(ABE_BOTTOM) ? 2 : 0;
                r->left += hiding(ABE_LEFT) ? 2 : 0;
                r->right -= hiding(ABE_RIGHT) ? 2 : 0;
            }
        }
        return 0;
    }
    case WM_NCHITTEST: {
        const LRESULT hit = DefWindowProcW(m_hwnd, msg, wp, lp);
        return hit == HTCLIENT ? hitTest(at) : hit;
    }

    // The maximise button and the bar are "outside" for Windows, which is what makes snap layouts
    // and dragging work. Hand the pointer to QML all the same, so hover and clicks behave.
    case WM_NCMOUSEMOVE:
        if (wp == HTMAXBUTTON || wp == HTCAPTION || wp == HTTOP) {
            if (!m_overCaption) {
                m_overCaption = true;
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_NONCLIENT, m_hwnd, 0};
                TrackMouseEvent(&track);
            }
            sendMouse(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
            if (wp == HTMAXBUTTON)
                return 0;
        }
        break;
    case WM_NCMOUSELEAVE:
        if (std::exchange(m_overCaption, false)) {
            POINT p{};
            GetCursorPos(&p);
            if (DefWindowProcW(m_hwnd, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y)) != HTCLIENT || WindowFromPoint(p) != m_hwnd)
                QWindowSystemInterface::handleLeaveEvent(m_window);
        }
        break;
    case WM_MOUSELEAVE: {
        // Moving from the picture onto the bar is not leaving the window.
        POINT p{};
        GetCursorPos(&p);
        if (WindowFromPoint(p) == m_hwnd && SendMessageW(m_hwnd, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y)) != HTNOWHERE) {
            const int hit = hitTest(p);
            if (hit == HTCAPTION || hit == HTMAXBUTTON || hit == HTTOP)
                return 0;
        }
        break;
    }
    case WM_NCLBUTTONDBLCLK:
    case WM_NCLBUTTONDOWN:
        if (wp == HTMAXBUTTON) {
            m_maxPressed = true;
            SetCapture(m_hwnd);
            sendMouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
            return 0;
        }
        // Windows waits half a second here to tell a click from a drag, and the film would stand still.
        if (wp == HTCAPTION && msg == WM_NCLBUTTONDOWN) {
            POINT p = at;
            ScreenToClient(m_hwnd, &p);
            PostMessageW(m_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
        }
        break;
    case WM_NCLBUTTONUP:
        if (wp == HTMAXBUTTON)
            return 0;
        break;
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (m_maxPressed) {
            POINT p = at;
            ClientToScreen(m_hwnd, &p);
            const bool up = msg == WM_LBUTTONUP;
            if (up) {
                m_maxPressed = false;
                ReleaseCapture();
            }
            sendMouse(up ? QEvent::MouseButtonRelease : QEvent::MouseMove, p, up ? Qt::NoButton : Qt::LeftButton,
                      up ? Qt::LeftButton : Qt::NoButton);
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (std::exchange(m_maxPressed, false)) // the click was taken away: release outside the button
            sendMouse(QEvent::MouseButtonRelease, {-32000, -32000}, Qt::NoButton, Qt::LeftButton);
        break;

    case WM_SYSCOMMAND:
        // Alt or F10 alone would freeze the app in an invisible menu. Alt+Space still works.
        if ((wp & 0xfff0) == SC_KEYMENU && lp != VK_SPACE)
            return 0;
        break;
    case WM_WINDOWPOSCHANGING:
        if (m_test) {
            auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
            pos->x = pos->y = -8000;
            pos->flags |= SWP_NOACTIVATE;
        }
        break;
    case WM_WINDOWPOSCHANGED: {
        const LRESULT result = DefSubclassProc(m_hwnd, msg, wp, lp);
        if (!m_hwnd)
            return result;
        rememberPlace();
        if (const bool max = IsZoomed(m_hwnd); max != m_wasMaximised && !m_fullscreen && !IsIconic(m_hwnd)) {
            m_wasMaximised = max;
            if (onMaximisedChanged)
                onMaximisedChanged();
        }
        return result;
    }
    case WM_ENDSESSION:
        if (wp && onSessionEnd)
            onSessionEnd();
        break;
    default:
        break;
    }
    if (onMessage && onMessage(msg, wp, lp))
        return msg == WM_APPCOMMAND ? TRUE : 0;
    return DefSubclassProc(m_hwnd, msg, wp, lp);
}
