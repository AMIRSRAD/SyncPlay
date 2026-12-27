#include "UiScale.h"

#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QtGui/private/qhighdpiscaling_p.h>
#include <QtGui/private/qwindow_p.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qwindowsysteminterface.h>

#include "../app/Settings.h"

void UiScale::apply(qreal factor) {
    const auto windows = QGuiApplication::topLevelWindows();
    if (windows.isEmpty()) {
        QHighDpiScaling::setGlobalFactor(factor);
        return;
    }
    // Qt warns that open windows will not know. They are told right below.
    static QtMessageHandler before;
    before = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString&) {});
    QHighDpiScaling::setGlobalFactor(factor);
    qInstallMessageHandler(before);
    for (QWindow* w : windows) {
        if (!w->handle())
            continue;
        QWindowPrivate::get(w)->updateDevicePixelRatio();
        // It covers the same pixels as before, which now count differently.
        QWindowSystemInterface::handleGeometryChange<QWindowSystemInterface::SynchronousDelivery>(w, w->handle()->geometry());
        if (w->windowStates() == Qt::WindowNoState)
            w->resize(w->size().expandedTo(w->minimumSize()));
        w->requestUpdate();
    }
}

void UiScale::follow() {
    auto* s = Settings::instance();
    apply(s->uiScale());
    // Queued: the change comes from a menu, which should not be rebuilt under its own click.
    QObject::connect(s, &Settings::uiScaleChanged, qApp, [s] { apply(s->uiScale()); }, Qt::QueuedConnection);
}
