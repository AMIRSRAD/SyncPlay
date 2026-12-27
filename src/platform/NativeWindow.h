#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <functional>
#include <windows.h>

#include "WindowMath.h"

// Makes the QML window a real Windows window without a visible frame.
// Created before the engine: it catches the window the moment its HWND exists, so the frame,
// position and hidden first frames are right before anything is on screen.
class NativeWindow : public QObject {
public:
    static NativeWindow& instance();

    // From main(), before the engine loads.
    void watchForWindow();
    QQuickWindow* window() const { return m_window; }
    HWND hwnd() const { return m_hwnd; }

    bool shown() const { return m_shown; }
    bool fullscreen() const { return m_fullscreen; }
    void setFullscreen(bool on);
    void setAlwaysOnTop(bool on);
    void bringToFront();
    // The window left on screen and its place written to Settings; called when closing.
    void saveState();

    // First frame is on screen.
    std::function<void()> onShown;
    std::function<void()> onFullscreenChanged;
    std::function<void()> onMaximisedChanged;
    // Windows shuts down or an installer asks: save now, the process may end after this returns.
    std::function<void()> onSessionEnd;
    // Messages for the taskbar buttons and media keys. Return true when handled.
    std::function<bool(UINT, WPARAM, LPARAM)> onMessage;

    // Resize border thickness for this window's screen.
    static int frameThickness(HWND hwnd);
    static QList<WindowMath::Monitor> monitors();

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    NativeWindow() = default;
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    void adopt(QQuickWindow* w);
    void dropLayered();
    void reveal();
    void place();
    void rememberPlace();
    int hitTest(POINT screen) const;
    WindowMath::Under under(QPointF scene) const;
    void sendMouse(QEvent::Type type, POINT screen, Qt::MouseButtons down, Qt::MouseButton button);

    QPointer<QQuickWindow> m_window;
    HWND m_hwnd = nullptr;
    QSize m_wanted;
    bool m_test = false;
    bool m_shown = false;
    bool m_fullscreen = false;
    bool m_onTop = false;
    bool m_maxPressed = false;
    bool m_overCaption = false;
    bool m_wasMaximised = false;
    WindowMath::Saved m_place;
};
