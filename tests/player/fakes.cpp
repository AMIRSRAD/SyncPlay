// Stand-ins for App, Library and the session's RemoteFile. Settings are the real ones.
#include "fakes.h"

#include <QJSEngine>

#include "App.h"
#include "Library.h"

namespace fakes {
QStringList toasts;
QHash<QString, double> resume;
std::function<std::shared_ptr<RemoteFile>(const std::string&)> remote;
}

struct App::Private {};
App::App(QObject* p) : QObject(p), d(new Private) {}
App::~App() = default;
App* App::instance() { static auto* s = new App; return s; }
App* App::create(QQmlEngine*, QJSEngine*) { return instance(); }
QString App::version() const { return {}; }
bool App::testMode() const { return true; }
bool App::fullscreen() const { return false; }
void App::setFullscreen(bool) {}
QString App::updateVersion() const { return {}; }
bool App::updateBusy() const { return false; }
double App::updateProgress() const { return 0; }
bool App::openWithRegistered() const { return false; }
void App::attachWindow(QQuickWindow*) {}
void App::openArguments(const QStringList&) {}
void App::pickMedia(bool) {}
void App::pickSubtitle() {}
void App::pickAudio() {}
void App::pickChatFile() {}
void App::pickShader() {}
void App::pickScreenshotFolder() {}
void App::dropped(const QList<QUrl>&, bool) {}
void App::copyText(const QString&) {}
QString App::clipboardText() const { return {}; }
bool App::pasteImageToChat() { return false; }
void App::openLink(const QString&) {}
void App::showInFolder(const QString&) {}
void App::openPath(const QString&) {}
void App::setOpenWithRegistered(bool) {}
void App::checkForUpdates() {}
void App::installUpdate() {}
void App::updateYtDlp() {}
QString App::ytDlpState() const { return {}; }
QString App::ytDlpVersion() const { return {}; }
double App::ytDlpProgress() const { return 0; }
void App::openLogFolder() {}
void App::notifyMessage(const QString&, const QString&) {}
void App::toast(const QString& text, const QString& kind) { fakes::toasts << text; emit toastRequested(text, kind); }
QString App::formatTime(double s) { const int t = int(s); return QString::asprintf("%d:%02d", t / 60, t % 60); }
QString App::fileSize(double) const { return {}; }

struct Library::Private {};
Library::Library(QObject* p) : QAbstractListModel(p), d(new Private) {}
Library::~Library() = default;
Library* Library::instance() { static auto* s = new Library; return s; }
Library* Library::create(QQmlEngine*, QJSEngine*) { return instance(); }
int Library::rowCount(const QModelIndex&) const { return 0; }
QVariant Library::data(const QModelIndex&, int) const { return {}; }
QHash<int, QByteArray> Library::roleNames() const { return {}; }
QVariantMap Library::latest() const { return {}; }
void Library::remove(int) {}
void Library::undoRemove() {}
void Library::clear() {}
double Library::resumePosition(const QString& path) const { return fakes::resume.value(path, -1); }

std::shared_ptr<RemoteFile> openRemoteFile(const std::string& id) { return fakes::remote ? fakes::remote(id) : nullptr; }
