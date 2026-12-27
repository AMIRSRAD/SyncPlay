// STUB: replaced by the owner of this file.
#include <QCoreApplication>
#include "calls.h"
#include "App.h"

#include "Settings.h"

struct App::Private {
};
App::App(QObject* parent) : QObject(parent), d(new Private) {}
App::~App() = default;
App* App::instance() { static auto* s = new App; return s; }
App* App::create(QQmlEngine*, QJSEngine*) { auto* s = instance(); QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership); return s; }
QString App::version() const { return QStringLiteral(SYNCPLAY_VERSION); }
bool App::testMode() const { return Settings::testMode(); }
// Remembered only while a check wants it: pressing every button must not change the window each time.
namespace { bool full = false; }
bool App::fullscreen() const { return full; }
void App::setFullscreen(bool on)  { called(__func__); if (qApp->property("realFullscreen").toBool() && on != full) { full = on; emit fullscreenChanged(); } }
QString App::updateVersion() const { return {}; }
bool App::updateBusy() const { return {}; }
double App::updateProgress() const { return {}; }
bool App::openWithRegistered() const { return {}; }
void App::attachWindow(QQuickWindow* window)  { m_window = window; }
void App::openArguments(const QStringList& args)  { called(__func__); }
void App::pickMedia(bool addToPlaylist)  { called(__func__); }
void App::pickSubtitle()  { called(__func__); }
void App::pickAudio()  { called(__func__); }
void App::pickChatFile()  { called(__func__); }
void App::pickShader()  { called(__func__); }
void App::pickScreenshotFolder()  { called(__func__); }
void App::dropped(const QList<QUrl>& urls, bool toChat)  { called(__func__); }
void App::copyText(const QString& text)  { called(__func__); }
QString App::clipboardText() const { return {}; }
bool App::pasteImageToChat()  { return {}; }
void App::openLink(const QString& url)  { called(__func__); }
void App::showInFolder(const QString& path)  { called(__func__); }
void App::openPath(const QString& path)  { called(__func__); }
void App::setOpenWithRegistered(bool on)  { called(__func__); }
void App::checkForUpdates()  { called(__func__); }
void App::installUpdate()  { called(__func__); }
void App::updateYtDlp()  { called(__func__); }
QString App::ytDlpState() const { return QStringLiteral("idle"); }
QString App::ytDlpVersion() const { return QStringLiteral("2026.12.12"); }
double App::ytDlpProgress() const { return {}; }
void App::openLogFolder()  { called(__func__); }
void App::notifyMessage(const QString& sender, const QString& text)  { called(__func__); }
void App::toast(const QString& text, const QString& kind)  { emit toastRequested(text, kind); }
QString App::formatTime(double seconds)  { int s=int(seconds<0?0:seconds),h=s/3600,m=s/60%60; return h?QString::asprintf("%d:%02d:%02d",h,m,s%60):QString::asprintf("%d:%02d",m,s%60); }
QString App::fileSize(double bytes) const { return QString::number(bytes/1e6,'f',1)+QStringLiteral(" MB"); }
