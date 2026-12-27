#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

#include <atomic>
#include <clocale>
#include <cstdio>
#include <thread>
#include <windows.h>
#include <shellapi.h>

#include "App.h"
#include "CrashDump.h"
#include "LatinKeys.h"
#include "Library.h"
#include "MpvPlayer.h"
#include "NativeWindow.h"
#include "Session.h"
#include "Settings.h"
#include "SingleInstance.h"
#include "UiScale.h"
#include "core/logging.h"
#include "core/net_proxy.h"

// SYNCPLAY_TIMING=1 prints how long each step took since the process began.
static void step(const char* name) {
    static const bool on = qEnvironmentVariableIsSet("SYNCPLAY_TIMING");
    if (!on)
        return;
    FILETIME start{}, unused{}, now{};
    GetProcessTimes(GetCurrentProcess(), &start, &unused, &unused, &unused);
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](FILETIME f) { return quint64(f.dwHighDateTime) << 32 | f.dwLowDateTime; };
    std::fprintf(stderr, "%6.1f ms  %s\n", double(ticks(now) - ticks(start)) / 1e4, name);
    std::fflush(stderr);
}

static QtMessageHandler g_print;
static void logMessage(QtMsgType type, const QMessageLogContext& context, const QString& text) {
    if (type != QtDebugMsg && SyncPlayLog::IsEnabled())
        LogWarn("qt") << text.toStdString();
    g_print(type, context, text);
}

// A network drive or a driver that never answers must not keep the process in Task Manager
// after the window is gone. Everything worth keeping is saved before this can fire.
static void endInAnyCase(int seconds) {
    std::thread([seconds] {
        Sleep(DWORD(seconds) * 1000);
        TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
}

int main(int argc, char** argv) {
    const QString dataDir = Settings::dataDir();
    installCrashDumps(reinterpret_cast<const wchar_t*>(QString(dataDir).replace('/', '\\').utf16()));
    QStringList args;
    {
        int count = 0;
        if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
            for (int i = 1; i < count; ++i)
                args << QString::fromWCharArray(wide[i]);
            LocalFree(wide);
        }
    }
    args = SingleInstance::absolute(args); // also drops "--" options
    const bool test = Settings::testMode();
    if (!test) {
        if (SingleInstance::handOver(args))
            return 0;
        SingleInstance::listen([](const QStringList& more) {
            NativeWindow::instance().bringToFront();
            App::instance()->openArguments(more);
        });
    }
    step("single instance checked");

    QGuiApplication::setApplicationName("SyncPlay2"); // names Qt's cache folder; 1.x is "SyncPlay"
    QGuiApplication::setApplicationVersion(SYNCPLAY_VERSION);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    // mpv draws on Qt's Direct3D 11 device; no other backend can work.
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle("Basic");
    QGuiApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C"); // libmpv refuses to start otherwise
    g_print = qInstallMessageHandler(logMessage);
    step("Qt ready");

    Settings* settings = Settings::instance();
    settings->load();
    // First of all listeners, so everyone else reads the new proxy when the switch is flipped.
    const auto proxy = [settings] { SetAppProxy(settings->useSystemProxy() ? DetectSystemProxy() : std::string()); };
    const auto logging = [settings, test] { SyncPlayLog::SetEnabled(settings->fileLogging() && !test); };
    proxy();
    logging();
    QObject::connect(settings, &Settings::useSystemProxyChanged, settings, proxy);
    QObject::connect(settings, &Settings::fileLoggingChanged, settings, logging);
    UiScale::follow();
    step("settings loaded");

    NativeWindow& native = NativeWindow::instance();
    native.watchForWindow();
    int result = 1;
    {
        QQmlApplicationEngine engine;
        QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); },
                         Qt::QueuedConnection);
        engine.loadFromModule("SyncPlay", "Main");
        if (engine.rootObjects().isEmpty())
            return 1;
        step("interface loaded");
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        App::instance()->attachWindow(window);
        new LatinKeys(window);
        QObject::connect(window, &QQuickWindow::frameSwapped, &app, [] { step("first frame on screen"); },
                         static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
        if (!window->isVisible())
            window->show();

        // UI check without touching the desktop: SYNCPLAY_SHOT=file.png saves the window and quits.
        if (const QString shot = qEnvironmentVariable("SYNCPLAY_SHOT"); !shot.isEmpty()) {
            const int wait = qEnvironmentVariableIsSet("SYNCPLAY_SHOT_MS") ? qEnvironmentVariableIntValue("SYNCPLAY_SHOT_MS") : 1500;
            QTimer::singleShot(wait, window, [window, shot] { window->grabWindow().save(shot); QCoreApplication::quit(); });
        }
        App::instance()->openArguments(args);
        result = app.exec();
        step("closing");

        // The window goes first, so closing feels immediate; then goodbyes, film, settings.
        native.saveState();
        window->hide();
        endInAnyCase(8);
        SingleInstance::stopListening();
        Library::instance()->flush();
        settings->save();
        Session::instance()->shutdown(2000);
        step("room closed");
    } // the picture lets go of mpv while Qt's renderer still exists
    delete MpvPlayer::instance();
    settings->save();
    step("done");
    return result;
}
