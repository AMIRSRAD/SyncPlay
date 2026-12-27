#include "WindowMath.h"

#include <QStringList>

namespace WindowMath {

QString encode(const Saved& s) {
    return QStringLiteral("2;%1;%2;%3;%4;%5;%6").arg(s.normal.left).arg(s.normal.top).arg(s.normal.right)
        .arg(s.normal.bottom).arg(s.dpi).arg(s.maximised ? 1 : 0);
}

std::optional<Saved> decode(const QString& text) {
    const QStringList p = text.split(';');
    if (p.size() < 7 || p[0] != QLatin1String("2"))
        return {};
    int v[6];
    for (int i = 0; i < 6; ++i) {
        bool ok = false;
        v[i] = p[i + 1].toInt(&ok);
        if (!ok || std::abs(v[i]) > 200000)
            return {};
    }
    Saved s{{v[0], v[1], v[2], v[3]}, v[4], v[5] != 0};
    if (width(s.normal) < 100 || height(s.normal) < 100 || s.dpi < 48 || s.dpi > 960)
        return {};
    return s;
}

RECT centred(int w, int h, const Monitor& m) {
    w = std::min(w, width(m.work));
    h = std::min(h, height(m.work));
    const int x = m.work.left + (width(m.work) - w) / 2, y = m.work.top + (height(m.work) - h) / 2;
    return {x, y, x + w, y + h};
}

RECT place(const Saved& s, const QList<Monitor>& monitors) {
    if (monitors.isEmpty())
        return s.normal;
    const int need = 48 * s.dpi / 96;
    const RECT bar{s.normal.left, s.normal.top, s.normal.right, s.normal.top + need};
    const Monitor* best = nullptr;
    int bestArea = 0;
    for (const Monitor& m : monitors) {
        RECT seen{};
        if (!IntersectRect(&seen, &bar, &m.work) || width(seen) < need * 2 || height(seen) < need / 3)
            continue;
        if (const int area = width(seen) * height(seen); area > bestArea) {
            best = &m;
            bestArea = area;
        }
    }
    const Monitor* target = best;
    if (!target)
        for (const Monitor& m : monitors)
            if (!target || m.primary)
                target = &m;
    // The same size to the eye when the screen's scaling is not what it was.
    const int w = MulDiv(width(s.normal), target->dpi, s.dpi), h = MulDiv(height(s.normal), target->dpi, s.dpi);
    if (!best)
        return centred(w, h, *target);
    RECT r{s.normal.left, s.normal.top, s.normal.left + w, s.normal.top + h};
    // The invisible resize border may hang over the edge, as it does for every snapped window.
    const int slack = 16 * target->dpi / 96;
    if (w > width(target->work) + 2 * slack || h > height(target->work) + slack)
        return centred(w, h, *target);
    return r;
}

Saved moved(const Saved& s, const Monitor& from, const Monitor& to) {
    const int w = std::min(MulDiv(width(s.normal), to.dpi, s.dpi), width(to.work));
    const int h = std::min(MulDiv(height(s.normal), to.dpi, s.dpi), height(to.work));
    const int x = to.work.left + MulDiv(s.normal.left - from.work.left, to.dpi, s.dpi);
    const int y = to.work.top + MulDiv(s.normal.top - from.work.top, to.dpi, s.dpi);
    Saved r{{}, to.dpi, s.maximised};
    r.normal.left = std::clamp(x, int(to.work.left), int(to.work.right) - w);
    r.normal.top = std::clamp(y, int(to.work.top), int(to.work.bottom) - h);
    r.normal.right = r.normal.left + w;
    r.normal.bottom = r.normal.top + h;
    return r;
}

int hitTest(POINT p, int clientWidth, int frame, Under under) {
    // Over buttons only a thin strip resizes, so their upper part stays clickable.
    const int top = under == Under::Control || under == Under::MaxButton ? frame / 4 : frame;
    if (p.y >= 0 && p.y < top) {
        if (p.x < frame)
            return HTTOPLEFT;
        if (p.x >= clientWidth - frame)
            return HTTOPRIGHT;
        return HTTOP;
    }
    switch (under) {
    case Under::TitleBar: return HTCAPTION;
    case Under::MaxButton: return HTMAXBUTTON;
    default: return HTCLIENT;
    }
}

} // namespace WindowMath
