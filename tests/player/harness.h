#pragma once
// A real mpv, a real off-screen Quick window, no sound. Shared by the tests and the benchmark.

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <clocale>
#include <cstdio>
#include <functional>

#include "MpvPlayer.h"
#include "PlayerPrivate.h"
#include "Settings.h"
#include "VideoItem.h"

struct PlayerProbe { // looks inside the player
    static auto& d() { return *MpvPlayer::instance()->d; }
};

inline bool waitFor(const std::function<bool()>& ok, int ms = 5000) {
    QElapsedTimer t;
    t.start();
    while (!ok()) {
        if (t.elapsed() > ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return true;
}
inline void run(int ms) { waitFor([] { return false; }, ms); }

inline QString media(const char* name) { return QDir::toNativeSeparators(QStringLiteral(TEST_MEDIA "/") + QLatin1String(name)); }

struct Stage {
    QQuickWindow window;
    VideoItem* film = nullptr;
    explicit Stage(QSize size = {960, 540}, bool show = true) {
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        window.setColor(QColor(10, 20, 30));
        film = new VideoItem(window.contentItem());
        QObject::connect(&window, &QWindow::widthChanged, &window, [this] { fit(); });
        QObject::connect(&window, &QWindow::heightChanged, &window, [this] { fit(); });
        window.setGeometry(-6000, -6000, size.width(), size.height());
        fit();
        if (show) window.show();
    }
    void fit() { film->setSize(QSizeF(window.size())); }
};

inline void prepare(const QString& data) {
    qputenv("SYNCPLAY_TEST", "1");
    qputenv("SYNCPLAY_DATA_DIR", data.toUtf8());
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
}
