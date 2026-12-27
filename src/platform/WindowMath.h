#pragma once

#include <QList>
#include <QString>
#include <algorithm>
#include <optional>
#include <windows.h>

// Window arithmetic without a window, so it can be tested. All rectangles are physical
// pixels in virtual-screen coordinates.
namespace WindowMath {

struct Monitor {
    RECT work{};
    int dpi = 96;
    bool primary = false;
};

struct Saved {
    RECT normal{};
    int dpi = 96;
    bool maximised = false;
};

inline int width(const RECT& r) { return r.right - r.left; }
inline int height(const RECT& r) { return r.bottom - r.top; }

// Settings.windowState: "2;left;top;right;bottom;dpi;maximised"
QString encode(const Saved& s);
std::optional<Saved> decode(const QString& text);

// Where to put a window that was at `s`. Keeps the position only when its title bar can still be
// reached on a screen; otherwise it is centred on the main one. Never larger than the work area.
RECT place(const Saved& s, const QList<Monitor>& monitors);
RECT centred(int w, int h, const Monitor& m);
// A maximised window was sent to another screen: its normal place goes along, at the same spot there.
Saved moved(const Saved& s, const Monitor& from, const Monitor& to);

enum class Under { Nothing, TitleBar, Control, MaxButton };
// WM_NCHITTEST inside the client area. `frame` is the resize border, 0 when the window cannot be
// resized. The real edges on the other three sides lie outside the client area.
int hitTest(POINT clientPoint, int clientWidth, int frame, Under under);

} // namespace WindowMath
