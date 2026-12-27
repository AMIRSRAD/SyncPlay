#include "Fakes.h"

#include <QDir>
#include <QThread>
#include <QTimer>

#include "App.h"
#include "MpvPlayer.h"
#include "Session.h"
#include "Settings.h"

// ---------------------------------------------------------------- player

Film& film() { static Film f; return f; }
static MpvPlayer& p() { return *MpvPlayer::instance(); }

struct MpvPlayer::Private {};
MpvPlayer::MpvPlayer(QObject* parent) : QObject(parent), d(new Private) {}
MpvPlayer::~MpvPlayer() = default;
MpvPlayer* MpvPlayer::instance() { static auto* s = new MpvPlayer; return s; }
MpvPlayer* MpvPlayer::create(QQmlEngine*, QJSEngine*) { return instance(); }
bool MpvPlayer::loadFile(const std::string& path) { open(QString::fromStdString(path)); return true; }
void MpvPlayer::play() {
    ++film().plays;
    if (film().playing || !film().has) return;
    const bool again = std::exchange(film().ended, false);
    film().playing = true; film().since.start();
    emit playingChanged();
    if (again) seek(0);
}
void MpvPlayer::pause() {
    ++film().pauses;
    if (!film().playing) return;
    film().time = film().now(); film().playing = false;
    emit playingChanged();
}
void MpvPlayer::seek(double t) {
    film().seeks.append(t);
    if (!film().has) return;
    film().seekTo = t; film().seeking = true;
    if (!film().slowSeeks) QTimer::singleShot(5, this, [] { filmLanded(); });
}
void MpvPlayer::setSpeed(double s) {
    if (s == film().speed) return;
    film().time = film().now(); film().since.start(); film().speed = s;
    emit speedChanged();
}
bool MpvPlayer::isPlaying() const { return film().playing; }
double MpvPlayer::currentTime() const { return film().now(); }
double MpvPlayer::duration() const { return film().duration; }
double MpvPlayer::speed() const { return film().speed; }
bool MpvPlayer::isSeeking() const { return film().seeking; }
void MpvPlayer::open(const QString& path, double at) { film().opened = path; film().openedAt = at; }
void MpvPlayer::openRemoteFile(const QString& id, const QString& name, qint64, double at) {
    film().remote = id; film().title = name; film().openedAt = at;
}
void MpvPlayer::retry() { ++film().retries; }
void MpvPlayer::addSubtitle(const QString& path) { film().subtitles.append(path); }
void MpvPlayer::grabFrame(QSize, std::function<void(QImage)> done) {
    QTimer::singleShot(0, this, [done] { done(film().picture); });
}
bool MpvPlayer::hasMedia() const { return film().has; }
bool MpvPlayer::loading() const { return film().loading; }
QString MpvPlayer::path() const { return film().path; }
QString MpvPlayer::title() const { return film().title; }
bool MpvPlayer::isStream() const { return film().stream; }
bool MpvPlayer::isLive() const { return false; }
bool MpvPlayer::hasVideo() const { return film().has && film().video; }
bool MpvPlayer::playingNow() const { return film().playing; }
double MpvPlayer::position() const { return film().now(); }
double MpvPlayer::mediaDuration() const { return film().duration; }
bool MpvPlayer::buffering() const { return film().buffering; }
bool MpvPlayer::recovering() const { return film().recovering; }
bool MpvPlayer::ended() const { return film().ended; }
double MpvPlayer::playSpeed() const { return film().speed; }
// Not used here, only needed to link.
void MpvPlayer::openMany(const QStringList&, bool) {}
void MpvPlayer::closeMedia() {}
void MpvPlayer::stepFrame(int) {}
void MpvPlayer::next() {}
void MpvPlayer::previous() {}
void MpvPlayer::playlistPlay(int) {}
void MpvPlayer::playlistRemove(int) {}
void MpvPlayer::playlistMove(int, int) {}
void MpvPlayer::playlistShuffle() {}
void MpvPlayer::addExternalAudio(const QString&) {}
void MpvPlayer::cycleSubtitle() {}
void MpvPlayer::cycleAudio() {}
void MpvPlayer::toggleLoopPoint() {}
void MpvPlayer::clearLoop() {}
void MpvPlayer::screenshot(bool) {}
void MpvPlayer::requestPreview(double) {}
QSize MpvPlayer::videoSize() const { return {}; }
QString MpvPlayer::videoInfo() const { return {}; }
double MpvPlayer::bufferedTo() const { return 0; }
int MpvPlayer::bufferPercent() const { return 0; }
QVariantList MpvPlayer::audioTracks() const { return {}; }
QVariantList MpvPlayer::subtitleTracks() const { return {}; }
int MpvPlayer::audioTrack() const { return 0; }
void MpvPlayer::setAudioTrack(int) {}
int MpvPlayer::subtitleTrack() const { return 0; }
void MpvPlayer::setSubtitleTrack(int) {}
double MpvPlayer::audioDelay() const { return 0; }
void MpvPlayer::setAudioDelay(double) {}
double MpvPlayer::subtitleDelay() const { return 0; }
void MpvPlayer::setSubtitleDelay(double) {}
QVariantList MpvPlayer::chapters() const { return {}; }
QVariantList MpvPlayer::playlist() const { return {}; }
int MpvPlayer::playlistIndex() const { return 0; }
bool MpvPlayer::hasNext() const { return false; }
bool MpvPlayer::hasPrevious() const { return false; }
double MpvPlayer::loopStart() const { return -1; }
double MpvPlayer::loopEnd() const { return -1; }
QVariantList MpvPlayer::audioDevices() const { return {}; }
QString MpvPlayer::aspect() const { return {}; }
void MpvPlayer::setAspect(const QString&) {}
double MpvPlayer::zoom() const { return 1; }
void MpvPlayer::setZoom(double) {}
int MpvPlayer::rotation() const { return 0; }
void MpvPlayer::setRotation(int) {}
double MpvPlayer::subtitleLift() const { return 0; }
void MpvPlayer::setSubtitleLift(double) {}
QColor MpvPlayer::pictureColor() const { return {}; }
bool MpvPlayer::statsOn() const { return false; }
void MpvPlayer::setStatsOn(bool) {}
QVariantList MpvPlayer::stats() const { return {}; }
void MpvPlayer::setDuck(double) {}
mpv_handle* MpvPlayer::mpv() const { return nullptr; }

void filmLoaded(const QString& path, const QString& title, double duration, bool stream) {
    // The order in which the real player says these things.
    Film& f = film();
    f.has = f.loading = true; f.path = path; f.title = title; f.duration = 0; f.stream = stream;
    f.time = 0; f.since.start(); f.ended = false; f.seeking = false;
    emit p().loadingChanged(); emit p().mediaChanged(); emit p().durationChanged();
    if (f.autoplay && !f.playing) { f.playing = true; emit p().playingChanged(); }
    f.duration = duration;
    emit p().mediaChanged(); emit p().durationChanged();
    emit p().fileLoaded();
    f.loading = false; emit p().loadingChanged();
    if (!f.seeking) emit p().seekLanded();
}
void filmClosed() {
    film() = Film();
    emit p().mediaChanged(); emit p().durationChanged(); emit p().playingChanged();
}
void filmLanded() {
    if (!film().seeking) return;
    film().time = film().seekTo; film().since.start(); film().seeking = false;
    emit p().seekLanded();
}
void filmBuffering(bool on) { film().buffering = on; emit p().bufferingChanged(); }
void filmReload(bool start) {
    if (start) { film().recovering = true; film().time = 0; film().since.start(); emit p().reloadStarted(); }
    else { film().recovering = false; emit p().reloadFinished(); }
}
void filmFailed() { // could not be opened: the player is empty again
    filmClosed();
    emit p().failed(QStringLiteral("The stream was lost."));
}

// ---------------------------------------------------------------- app and settings

Told& told() { static Told t; return t; }

struct App::Private {};
App::App(QObject* parent) : QObject(parent), d(new Private) {}
App::~App() = default;
App* App::instance() { static auto* s = new App; return s; }
App* App::create(QQmlEngine*, QJSEngine*) { return instance(); }
QString App::version() const { return QStringLiteral("test"); }
bool App::testMode() const { return true; }
bool App::fullscreen() const { return false; }
void App::setFullscreen(bool) {}
QString App::updateVersion() const { return {}; }
bool App::updateBusy() const { return false; }
double App::updateProgress() const { return 0; }
bool App::openWithRegistered() const { return false; }
void App::attachWindow(QQuickWindow*) {}
void App::openArguments(const QStringList& args) { told().arguments += args; }
void App::pickMedia(bool) {}
void App::pickSubtitle() {}
void App::pickAudio() {}
void App::pickChatFile() {}
void App::pickShader() {}
void App::pickScreenshotFolder() {}
void App::dropped(const QList<QUrl>&, bool) {}
void App::copyText(const QString& text) { told().copied.append(text); }
QString App::clipboardText() const { return {}; }
bool App::pasteImageToChat() { return false; }
void App::openLink(const QString&) {}
void App::showInFolder(const QString& path) { told().shown.append(path); }
void App::openPath(const QString& path) { told().opened.append(path); }
void App::setOpenWithRegistered(bool) {}
void App::checkForUpdates() {}
void App::installUpdate() {}
void App::updateYtDlp() {}
QString App::ytDlpState() const { return {}; }
QString App::ytDlpVersion() const { return {}; }
double App::ytDlpProgress() const { return 0; }
void App::openLogFolder() {}
void App::notifyMessage(const QString& sender, const QString& text) { told().notified.append(sender + QStringLiteral(": ") + text); }
void App::toast(const QString& text, const QString& kind) {
    told().toasts.append(text);
    told().toastKind = kind;
}
QString App::formatTime(double seconds) {
    const int s = int(seconds < 0 ? 0 : seconds), h = s / 3600, m = s / 60 % 60;
    return h ? QString::asprintf("%d:%02d:%02d", h, m, s % 60) : QString::asprintf("%d:%02d", m, s % 60);
}
QString App::fileSize(double) const { return {}; }

Settings::Settings(QObject* parent) : QObject(parent) {}
Settings* Settings::instance() { static auto* s = new Settings; return s; }
Settings* Settings::create(QQmlEngine*, QJSEngine*) { return instance(); }
#define X(type, name, setter, def) \
    void Settings::setter(const type& value) { if (m_##name == value) return; m_##name = value; emit name##Changed(); }
SYNCPLAY_SETTINGS(X)
#undef X
void Settings::load() {}
void Settings::save() {}
void Settings::scheduleSave() {}
void Settings::clearAccent() {}
void Settings::resetPicture() {}
void Settings::resetSubtitleStyle() {}
QString Settings::defaultNickname() { return {}; }
bool Settings::testMode() { return true; }
QString Settings::dataDir() { return ::dataDir(); }

QString dataDir() {
    static const QString dir = [] {
        const QString d = QDir::fromNativeSeparators(qEnvironmentVariable("SYNCPLAY_DATA_DIR"));
        QDir().mkpath(d);
        return d;
    }();
    return dir;
}
QString scratch(const QString& name) {
    QDir().mkpath(dataDir() + QStringLiteral("/scratch"));
    return dataDir() + QStringLiteral("/scratch/") + name;
}

// ---------------------------------------------------------------- people

static QList<SyncSession*> s_cores;
static QList<OldApp*> s_old;

Friend::Friend(const char* name) {
    core.setNickname(name);
    SyncSession::SessionOptions o;
    o.testMode = true;
    core.setOptions(o);
    SyncSession::Events e;
    e.chat = [this](const SyncSession::ChatMessage& m) {
        messages.push_back(m);
        chat.append(QString::fromStdString(m.text));
        senders.append(QString::fromStdString(m.sender));
    };
    e.reaction = [this](const std::string&, const std::string& emoji) { reactions.append(QString::fromStdString(emoji)); };
    e.action = [this](const std::string& who, const std::string& what, double) {
        actions.append(QString::fromStdString(who + " " + what));
    };
    core.setEvents(std::move(e));
    core.setOpenUrlCallback([this](const std::string& url) { links.append(QString::fromStdString(url)); });
    s_cores.append(&core);
}
Friend::~Friend() { s_cores.removeOne(&core); core.disconnectSession(); }
void Friend::join(int port, const QString& code) {
    core.joinSession("ws://127.0.0.1:" + std::to_string(port), code.toStdString());
}
void Friend::host(int port) {
    core.setSignalingPort(port);
    core.startHostSession();
    pump(5000, [this] { return core.signalingState() == "Connected"; });
}

OldApp::OldApp(int port) : ws(std::make_shared<rtc::WebSocket>()) {
    ws->onMessage([](rtc::binary) {}, [this](rtc::string s) {
        const std::lock_guard lock(m_lock);
        m_new.push_back(std::move(s));
    });
    s_old.append(this);
    ws->open("ws://127.0.0.1:" + std::to_string(port));
    pump(3000, [this] { return ws->isOpen(); });
}
OldApp::~OldApp() { s_old.removeOne(this); ws->resetCallbacks(); ws->close(); }
void OldApp::join(const QString& code, const char* name) {
    say(R"({"type":"join","role":"guest","code":")" + code.toStdString() + R"(","name":")" + name + "\"}");
}
void OldApp::say(const std::string& json) { ws->send(json); }
bool OldApp::heard(const std::string& part) {
    {
        const std::lock_guard lock(m_lock);
        for (auto& s : m_new) got.push_back(std::move(s));
        m_new.clear();
    }
    for (const auto& s : got)
        if (s.find(part) != std::string::npos) return true;
    return false;
}

Cable::Cable(int to) {
    m_server.listen(QHostAddress::LocalHost, 0);
    connect(&m_server, &QTcpServer::newConnection, this, [this, to] {
        while (auto* a = m_server.nextPendingConnection()) {
            if (!m_in) {
                a->abort();
                a->deleteLater();
                continue;
            }
            auto* b = new QTcpSocket(this);
            m_sockets << a << b;
            b->connectToHost(QHostAddress::LocalHost, quint16(to));
            const auto pass = [](QTcpSocket* from, QTcpSocket* into) {
                QObject::connect(from, &QTcpSocket::readyRead, into, [from, into] {
                    if (into->state() == QAbstractSocket::ConnectedState) into->write(from->readAll());
                });
                QObject::connect(from, &QTcpSocket::disconnected, into, [into] { into->disconnectFromHost(); });
            };
            pass(a, b);
            pass(b, a);
            QObject::connect(b, &QTcpSocket::connected, a, [a, b] { b->write(a->readAll()); });
        }
    });
}
void Cable::pull() {
    m_in = false;
    for (auto* s : std::as_const(m_sockets)) s->abort();
    m_sockets.clear();
}

int freePort() {
    QTcpServer s;
    s.listen(QHostAddress::LocalHost, 0);
    return s.serverPort();
}

extern bool g_trace;
int traceMs();
static void traceStates() {
    static QHash<const void*, QString> last;
    const auto told = [](const void* who, const QString& now) {
        if (last.value(who) == now) return;
        last[who] = now;
        std::printf("%6d  %s\n", traceMs(), now.toUtf8().constData());
    };
    auto& s = *Session::instance();
    told(&s, QStringLiteral("== me: %1, %2 people, \"%3\"").arg(s.state()).arg(s.peopleCount()).arg(s.statusText()));
    for (auto* c : std::as_const(s_cores))
        told(c, QStringLiteral("== friend %1: %2, host online %3").arg(s_cores.indexOf(c)).arg(
                    QString::fromStdString(c->signalingState())).arg(c->hostOnline()));
}

bool pump(int ms, const std::function<bool()>& until) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        for (auto* c : std::as_const(s_cores)) c->tick();
        if (g_trace) traceStates();
        if (until && until()) return true;
        QThread::msleep(2);
    }
    return !until;
}
