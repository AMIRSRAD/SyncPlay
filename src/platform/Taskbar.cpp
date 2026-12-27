#include "Taskbar.h"

#include <QCoreApplication>
#include <QImage>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <shobjidl.h>

namespace {
constexpr UINT kFirstId = 1001; // Previous, Toggle, Next
enum Icon { Previous, Play, Pause, Next };

UINT buttonCreated() {
    static const UINT msg = RegisterWindowMessageW(L"TaskbarButtonCreated");
    return msg;
}

// Drawn, not taken from an icon font: those differ between Windows 10 and 11.
HICON drawIcon(Icon icon, int size) {
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    p.scale(size / 16.0, size / 16.0);
    const auto triangle = [&](qreal x, qreal w) { p.drawPolygon(QPolygonF{{x, 3}, {x + w, 8}, {x, 13}}); };
    if (icon == Previous) {
        p.translate(16, 0);
        p.scale(-1, 1);
    }
    switch (icon) {
    case Play: triangle(4, 9); break;
    case Pause: p.drawRect(QRectF(4, 3, 3, 10)); p.drawRect(QRectF(9, 3, 3, 10)); break;
    default: triangle(3, 8); p.drawRect(QRectF(11, 3, 2, 10)); break;
    }
    p.end();
    return image.toHICON();
}
} // namespace

Taskbar::~Taskbar() {
    if (m_list)
        m_list->Release();
    for (HICON i : m_icons)
        if (i)
            DestroyIcon(i);
}

bool Taskbar::message(UINT msg, WPARAM wp, LPARAM) {
    if (msg == buttonCreated()) { // also after Explorer restarts
        m_added = false;
        addButtons();
        return false;
    }
    if (msg == WM_COMMAND && HIWORD(wp) == THBN_CLICKED && LOWORD(wp) >= kFirstId && LOWORD(wp) < kFirstId + 3) {
        if (onCommand)
            onCommand(Command(LOWORD(wp) - kFirstId));
        return true;
    }
    return false;
}

void Taskbar::addButtons() {
    if (!m_list && (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_list))) ||
                    FAILED(m_list->HrInit()))) {
        if (m_list)
            m_list->Release();
        m_list = nullptr;
        return;
    }
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(m_window));
    for (int i = 0; i < 4; ++i)
        if (!m_icons[i])
            m_icons[i] = drawIcon(Icon(i), size);
    setButtons(true);
    const State s = std::exchange(m_state, {});
    m_progress = m_progressState = -1;
    update(s);
}

void Taskbar::setButtons(bool add) {
    if (!m_list || (!add && !m_added))
        return;
    THUMBBUTTON b[3]{};
    const auto set = [&](int i, Icon icon, const QString& tip, bool enabled) {
        b[i].dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        b[i].iId = kFirstId + UINT(i);
        b[i].hIcon = m_icons[icon];
        b[i].dwFlags = enabled ? THBF_ENABLED : THBF_DISABLED;
        wcsncpy_s(b[i].szTip, reinterpret_cast<const wchar_t*>(tip.utf16()), _TRUNCATE);
    };
    const auto tr = [](const char* t) { return QCoreApplication::translate("Taskbar", t); };
    set(0, Previous, tr("Previous"), m_state.hasPrevious);
    set(1, m_state.playing ? Pause : Play, m_state.playing ? tr("Pause") : tr("Play"), m_state.media);
    set(2, Next, tr("Next"), m_state.hasNext);
    if (add)
        m_added = SUCCEEDED(m_list->ThumbBarAddButtons(m_window, 3, b));
    else
        m_list->ThumbBarUpdateButtons(m_window, 3, b);
}

void Taskbar::update(const State& s) {
    const bool buttons = s.media != m_state.media || s.playing != m_state.playing || s.hasNext != m_state.hasNext ||
                         s.hasPrevious != m_state.hasPrevious;
    m_state = s;
    if (!m_list)
        return;
    if (buttons)
        setButtons(false);
    const bool known = s.media && std::isfinite(s.duration) && s.duration > 0.01;
    const int state = !known ? TBPF_NOPROGRESS : s.playing ? TBPF_NORMAL : TBPF_PAUSED;
    const int progress = known ? int(std::clamp(s.position / s.duration, 0.0, 1.0) * 500) : 0;
    if (state != m_progressState)
        m_list->SetProgressState(m_window, TBPFLAG(m_progressState = state));
    if (known && progress != m_progress)
        m_list->SetProgressValue(m_window, ULONGLONG(m_progress = progress), 500);
}
