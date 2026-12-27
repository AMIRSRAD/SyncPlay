// UI with demo content. SYNCPLAY_QML=<repo>/qml loads the .qml files from disk, so a look can be
// tuned without building.
#include <qpa/qwindowsysteminterface.h>
#include <QKeySequence>
#include <QTest>
#include <QDir>
#include <QDirIterator>
#include <QGuiApplication>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

#include <windows.h>

#include "App.h"
#include "Settings.h"
#include "UiScale.h"
#include "clicks.h"
#include "../../src/app/LatinKeys.h"

namespace {
struct FromDisk : QQmlAbstractUrlInterceptor {
    QHash<QString, QUrl> files;
    explicit FromDisk(const QString& dir) {
        for (QDirIterator it(dir, {"*.qml"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
            it.next(); files.insert(it.fileName(), QUrl::fromLocalFile(it.filePath()));
        }
    }
    QUrl intercept(const QUrl& url, DataType type) override {
        if (type != QmlFile && type != UrlString) return url;
        if (!url.path().startsWith("/qt/qml/SyncPlay/") && url.scheme() != "file") return url;
        return files.value(url.fileName(), url);
    }
};
}

int main(int argc, char** argv) {
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle("Basic");
    QGuiApplication app(argc, argv);
    UiScale::follow();
    QQmlApplicationEngine engine;
    FromDisk disk(qEnvironmentVariable("SYNCPLAY_QML"));
    if (!disk.files.isEmpty()) engine.addUrlInterceptor(&disk);
    engine.loadFromModule("SyncPlay", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    App::instance()->attachWindow(window);
    if (!qEnvironmentVariableIsSet("NOLATIN")) new LatinKeys(window);
    if (App::instance()->testMode()) {   // off-screen, no focus, no taskbar button
        window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        window->setPosition(-8000, 100);
    }
    window->show();
    // SYNCPLAY_KEYS="F11 Esc": press these after 700 ms, then go on as usual (a picture, say).
    if (const QString keys = qEnvironmentVariable("SYNCPLAY_KEYS"); !keys.isEmpty())
        QTimer::singleShot(700, window, [window, keys] {
            QWindowSystemInterface::handleFocusWindowChanged<QWindowSystemInterface::SynchronousDelivery>(window); // inside this process only
            for (const QString& k : keys.split(' ')) {
                const QKeyCombination c = QKeySequence::fromString(k)[0];
                QTest::keyClick(window, c.key(), c.keyboardModifiers()); QTest::qWait(150);
                QStringList chain; for (QObject* i = window->activeFocusItem(); i && chain.size() < 5; i = i->parent()) chain << i->metaObject()->className();
                qInfo("after %s: fullscreen %d, a sheet is open %d, focus %s", qPrintable(k), window->property("cinema").toBool(), window->property("sheetOpen").toBool(), qPrintable(chain.join(" < ")));
            }
        });
    if (qEnvironmentVariableIsSet("SYNCPLAY_CLICKS")) {
        QTimer::singleShot(600, window, [window] { QCoreApplication::exit(runClicks(window)); });
        return app.exec();
    }
    // Pictures drawn and processor time over 4 s, after things have settled.
    if (qEnvironmentVariableIsSet("SYNCPLAY_FRAMES")) {
        static int frames = 0;
        QObject::connect(window, &QQuickWindow::frameSwapped, window, [] { ++frames; }, Qt::DirectConnection);
        auto cpu = [] { FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
                        return ((quint64(k.dwHighDateTime) << 32 | k.dwLowDateTime) + (quint64(u.dwHighDateTime) << 32 | u.dwLowDateTime)) / 1e4; };
        QTimer::singleShot(5000, window, [window, cpu] {
            frames = 0; const double c = cpu();
            QTimer::singleShot(4000, window, [c, cpu] { printf("%.1f frames/s, %.1f%% of a core\n", frames / 4., (cpu() - c) / 40); fflush(stdout); QCoreApplication::quit(); });
        });
        return app.exec();
    }
    if (const QString shot = qEnvironmentVariable("SYNCPLAY_SHOT"); !shot.isEmpty())
        QTimer::singleShot(qEnvironmentVariableIsSet("SYNCPLAY_SHOT_MS") ? qEnvironmentVariableIntValue("SYNCPLAY_SHOT_MS") : 1300, window,
                           [window, shot] { window->grabWindow().save(shot); QCoreApplication::quit(); });
    return app.exec();
}
