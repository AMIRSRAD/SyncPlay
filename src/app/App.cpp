#include "App.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJSEngine>
#include <QMimeData>
#include <QThread>
#include <QTimer>
#include <cmath>
#include <thread>

#include "ChatModel.h"
#include "Control.h"
#include "FileDialogs.h"
#include "Library.h"
#include "LibraryStore.h"
#include "Links.h"
#include "MediaControls.h"
#include "MpvPlayer.h"
#include "NativeWindow.h"
#include "PlayerUtil.h"
#include "Session.h"
#include "Settings.h"
#include "ShellTools.h"
#include "Taskbar.h"
#include "Updater.h"
#include "YtDlp.h"

namespace {
const char* kReleasePage = "https://github.com/AMIRSRAD/SyncPlay/releases/latest";

const QString kVideoTypes = QStringLiteral("*.mp4;*.mkv;*.avi;*.mov;*.webm;*.m4v;*.ts;*.m2ts;*.mts;*.mpg;*.mpeg;*.wmv;*.flv;*.ogv;*.3gp;*.vob;*.m3u8;*.m3u");
const QString kAudioTypes = QStringLiteral("*.mp3;*.flac;*.m4a;*.aac;*.ogg;*.opus;*.wav;*.wma;*.mka;*.ac3;*.dts");
const QString kSoundTypes = QStringLiteral("*.mp3;*.m4a;*.aac;*.ac3;*.eac3;*.dts;*.flac;*.ogg;*.opus;*.wav;*.mka");
const QString kSubtitleTypes = QStringLiteral("*.srt;*.ass;*.ssa;*.vtt;*.sub;*.sup;*.idx;*.smi");

// What a drop, a launch or a dialog brought, sorted out on a worker thread: a sleeping network
// drive takes seconds to say what a path is.
struct Items {
    QStringList media, subtitles, pictures, other, gone;
};

Items sortOut(const QStringList& paths) {
    Items out;
    for (const QString& path : paths) {
        if (path.contains(QLatin1String("://"))) {
            (Links::isStreamUrl(path) ? out.media : out.other) << path;
            continue;
        }
        const QFileInfo info(path);
        if (!info.exists())
            out.gone << path;
        else if (info.isDir())
            out.media << Links::mediaIn(path);
        else if (Links::isSubtitle(path))
            out.subtitles << path;
        else if (Links::isImage(path))
            out.pictures << path;
        else
            (Links::isMedia(path) ? out.media : out.other) << path;
    }
    // An unknown type on its own may still be a film; mpv says so if it is not.
    if (out.media.isEmpty() && out.subtitles.isEmpty() && out.other.size() == 1 && !out.other[0].contains(QLatin1String("://")))
        out.media = std::exchange(out.other, {});
    return out;
}
} // namespace

struct App::Private {
    explicit Private(App* owner) : q(owner) {}
    App* q;
    bool test = false;
    QString testClipboard;
    std::optional<bool> openWith;

    std::unique_ptr<Updater> updater;
    Updater::Release release;
    bool checking = false, busy = false;
    double progress = 0;

    QString ytDlpState = QStringLiteral("idle"), ytDlpVersion;
    double ytDlpProgress = 0;
    bool ytDlpAsked = false;

    Taskbar taskbar;
    MediaControls media;
    QTimer beat; // collects player changes for the taskbar and the flyout
    int lastSource = 0;
    QElapsedTimer lastCommand;
    bool pausedByMinimise = false;
    QMetaObject::Connection playedSince;
    HANDLE power = nullptr;
    int powerState = 0;

    // Queue plays at once when nothing does (a second launch); Add never replaces the list.
    enum class Open { Replace, Queue, Add };
    int opens = 0, playedOpen = 0; // the last one asked for; the one that started a film last
    int started = 0;               // films opened from here; Control counts everybody's
    int elsewhere() const { return Control::instance()->opens() - started; } // Home, a pasted link
    void open(const QStringList& paths, Open how);
    bool openSorted(const Items& items, Open how);

    // Subtitles that came with a film wait until that film has loaded.
    struct { QString film; QStringList files; bool next = false; bool connected = false; } later;
    void addLater(const QString& film, const QStringList& subtitles, bool next);
    void pick(FileDialogs::Request r, std::function<void(QStringList)> done);
    void pickForFilm(FileDialogs::Request r, std::function<void(QString)> done);
    void startServices();
    void showState();
    void keepAwake(bool screen, bool system);
    void command(int source, MediaControls::Command c, bool toggle = false);
    bool windowMessage(UINT msg, WPARAM wp, LPARAM lp);
    void look(bool asked);
    void sendImage(const QImage& image);
};

App::App(QObject* parent) : QObject(parent), d(new Private(this)) { d->test = Settings::testMode(); }
App::~App() = default;

App* App::instance() {
    static auto* s = new App;
    return s;
}

App* App::create(QQmlEngine*, QJSEngine*) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

QString App::version() const { return QStringLiteral(SYNCPLAY_VERSION); }
bool App::testMode() const { return d->test; }

// --- Window ---------------------------------------------------------------------------------------

bool App::fullscreen() const { return NativeWindow::instance().fullscreen(); }
void App::setFullscreen(bool on) { NativeWindow::instance().setFullscreen(on); }

void App::attachWindow(QQuickWindow* window) {
    m_window = window;
    NativeWindow& native = NativeWindow::instance();
    native.onFullscreenChanged = [this] { emit fullscreenChanged(); };
    native.onMaximisedChanged = [this] { emit maximisedChanged(); };
    native.onMessage = [this](UINT msg, WPARAM wp, LPARAM lp) { return d->windowMessage(msg, wp, lp); };
    native.onSessionEnd = [] { // Windows shuts down: there may be no time after this
        NativeWindow::instance().saveState();
        Library::instance()->flush();
        Settings::instance()->save();
        Session::instance()->shutdown(1500);
    };
    if (native.shown())
        d->startServices();
    else
        native.onShown = [this] { d->startServices(); };

    Settings* s = Settings::instance();
    native.setAlwaysOnTop(s->keepOnTop());
    connect(s, &Settings::keepOnTopChanged, this, [s] { NativeWindow::instance().setAlwaysOnTop(s->keepOnTop()); });
    connect(window, &QWindow::windowStateChanged, this, [this, s](Qt::WindowState state) {
        MpvPlayer* p = MpvPlayer::instance();
        if (state == Qt::WindowMinimized) {
            // In a room this would stop everybody's film.
            if (s->pauseWhenMinimised() && p->playingNow() && p->hasMedia() && Session::instance()->peopleCount() < 2) {
                Control::instance()->pause();
                d->pausedByMinimise = true;
                // Played since, with the media keys for example: then it is no longer our pause.
                disconnect(d->playedSince);
                d->playedSince = connect(p, &MpvPlayer::playingChanged, this, [this, p] {
                    if (p->playingNow())
                        d->pausedByMinimise = false;
                });
            }
        } else if (std::exchange(d->pausedByMinimise, false) && p->hasMedia() && !p->playingNow())
            Control::instance()->play();
    });
}

// Everything the first frame does not need.
void App::Private::startServices() {
    MpvPlayer* p = MpvPlayer::instance();
    Settings* s = Settings::instance();
    // Clipboard pictures sent earlier; the chat has its own copies by now.
    std::thread([dir = Settings::dataDir() + "/outbox"] {
        for (const QFileInfo& f : QDir(dir).entryInfoList(QDir::Files))
            if (f.lastModified() < QDateTime::currentDateTime().addDays(-2))
                QFile::remove(f.filePath());
    }).detach();
    if (test)
        return;

    taskbar.attach(NativeWindow::instance().hwnd());
    taskbar.onCommand = [this](Taskbar::Command c) {
        c == Taskbar::Command::Toggle ? command(1, MediaControls::Command::Play, true)
                                      : command(1, c == Taskbar::Command::Next ? MediaControls::Command::Next
                                                                               : MediaControls::Command::Previous);
    };
    media.onCommand = [this](MediaControls::Command c) { command(2, c); };
    media.onSeek = [](double to) { Control::instance()->seek(to); };
    media.attach(NativeWindow::instance().hwnd());

    beat.setSingleShot(true);
    beat.setInterval(250);
    QObject::connect(&beat, &QTimer::timeout, q, [this] { showState(); });
    const auto soon = [this] { if (!beat.isActive()) beat.start(); };
    for (auto signal : {&MpvPlayer::mediaChanged, &MpvPlayer::playingChanged, &MpvPlayer::positionChanged,
                        &MpvPlayer::durationChanged, &MpvPlayer::playlistChanged, &MpvPlayer::speedChanged,
                        &MpvPlayer::videoInfoChanged, &MpvPlayer::endedChanged})
        QObject::connect(p, signal, q, soon);
    QObject::connect(Session::instance(), &Session::peopleChanged, q, soon);
    QObject::connect(Library::instance(), &Library::dataChanged, q, soon); // a poster arrived
    soon();

    // Entries of an installed copy are left alone while a test build runs, unless it is gone.
    std::thread([on = s->showInOpenWith()] {
        if (ShellTools::ownedByAnotherCopy())
            return;
        ShellTools::registerLinks();
        if (on)
            ShellTools::registerOpenWith(true);
    }).detach();

    if (s->checkForUpdates()) // after the start, when nobody waits for anything
        QTimer::singleShot(8000, q, [this] { look(false); });
}

void App::Private::showState() {
    MpvPlayer* p = MpvPlayer::instance();
    const bool playing = p->hasMedia() && p->playingNow() && !p->ended();
    taskbar.update({p->hasMedia(), playing, p->hasNext(), p->hasPrevious(), p->position(), p->mediaDuration()});

    MediaControls::State m;
    m.media = p->hasMedia();
    m.playing = playing;
    m.hasNext = p->hasNext();
    m.hasPrevious = p->hasPrevious();
    m.video = p->hasVideo() || p->loading();
    m.title = p->title();
    if (Session::instance()->active())
        m.subtitle = Session::instance()->roomName();
    m.position = p->position();
    m.duration = p->mediaDuration();
    m.speed = p->playSpeed();
    QByteArray poster;
    if (m.media)
        if (QFile f(Library::instance()->posterFile(p->path())); !f.fileName().isEmpty() && f.open(QIODevice::ReadOnly))
            poster = f.read(2 << 20);
    media.setPicture(poster);
    media.update(m);

    // The screen stays on while a film plays; the PC stays awake while others are here.
    keepAwake(playing && p->hasVideo(), playing || Session::instance()->peopleCount() > 1);
}

void App::Private::keepAwake(bool screen, bool system) {
    const int state = (screen ? 2 : 0) | (system ? 1 : 0);
    if (state == powerState)
        return;
    if (!power) {
        REASON_CONTEXT why{POWER_REQUEST_CONTEXT_VERSION, POWER_REQUEST_CONTEXT_SIMPLE_STRING};
        why.Reason.SimpleReasonString = const_cast<LPWSTR>(L"Playing a film");
        power = PowerCreateRequest(&why);
    }
    const auto set = [&](POWER_REQUEST_TYPE type, bool on, bool was) {
        if (on != was)
            on ? PowerSetRequest(power, type) : PowerClearRequest(power, type);
    };
    set(PowerRequestDisplayRequired, screen, powerState & 2);
    set(PowerRequestSystemRequired, system, powerState & 1);
    powerState = state;
}

// One key press can arrive twice: from the flyout and as a window message. The second one, from
// the other source, is dropped.
void App::Private::command(int source, MediaControls::Command c, bool toggle) {
    if (source != lastSource && lastCommand.isValid() && lastCommand.elapsed() < 400)
        return;
    lastSource = source;
    lastCommand.start();
    MpvPlayer* p = MpvPlayer::instance();
    if (!p->hasMedia())
        return;
    using C = MediaControls::Command;
    if (toggle)
        Control::instance()->toggle();
    else if (c == C::Play && !p->playingNow())
        Control::instance()->play();
    else if ((c == C::Pause || c == C::Stop) && p->playingNow())
        Control::instance()->pause();
    else if (c == C::Next)
        p->next();
    else if (c == C::Previous)
        p->previous();
}

bool App::Private::windowMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (test)
        return false;
    if (taskbar.message(msg, wp, lp))
        return true;
    if (msg != WM_APPCOMMAND)
        return false;
    using C = MediaControls::Command;
    switch (GET_APPCOMMAND_LPARAM(lp)) {
    case APPCOMMAND_MEDIA_PLAY_PAUSE: command(3, C::Play, true); return true;
    case APPCOMMAND_MEDIA_PLAY: command(3, C::Play); return true;
    case APPCOMMAND_MEDIA_PAUSE: command(3, C::Pause); return true;
    case APPCOMMAND_MEDIA_STOP: command(3, C::Stop); return true;
    case APPCOMMAND_MEDIA_NEXTTRACK: command(3, C::Next); return true;
    case APPCOMMAND_MEDIA_PREVIOUSTRACK: command(3, C::Previous); return true;
    default: return false; // volume keys belong to Windows
    }
}

// --- Opening things -----------------------------------------------------------------------------------

void App::openArguments(const QStringList& args) {
    QStringList paths;
    for (const QString& a : args) {
        if (a.isEmpty() || a.startsWith(QLatin1String("--")))
            continue;
        if (!a.startsWith(QLatin1String("syncplay:"), Qt::CaseInsensitive)) {
            paths << a;
            continue;
        }
        if (const auto invite = Links::parseInvite(a))
            emit inviteReceived(invite->code, invite->where, invite->link, Session::instance()->active());
        else
            toast(tr("That invite link isn't complete. Ask your friend for a new one."), QStringLiteral("warn"));
    }
    d->open(paths, Private::Open::Queue);
}

void App::Private::open(const QStringList& paths, Open how) {
    if (paths.isEmpty())
        return;
    const int slow = test ? qEnvironmentVariableIntValue("SYNCPLAY_TEST_SLOW_OPEN") : 0; // ms, like a sleeping drive
    std::thread([this, paths, how, slow, no = ++opens, before = elsewhere()] {
        if (slow)
            QThread::msleep(slow);
        const Items items = sortOut(paths);
        if (qApp)
            QMetaObject::invokeMethod(q, [this, items, how, no, before] {
                // Its drive was asleep, and a film chosen after it is on.
                if (how == Open::Replace && (no < playedOpen || before != elsewhere()))
                    return;
                if (openSorted(items, how))
                    playedOpen = no;
            }, Qt::QueuedConnection);
    }).detach();
}

void App::Private::addLater(const QString& film, const QStringList& subtitles, bool next) {
    MpvPlayer* p = MpvPlayer::instance();
    const auto here = [this, p] { return LibraryStore::keyOf(p->path()) == LibraryStore::keyOf(later.film); };
    if (!std::exchange(later.connected, true)) {
        QObject::connect(p, &MpvPlayer::fileLoaded, q, [this, p, here] {
            const bool right = here();
            if (!right && !later.next)
                return; // its turn in the playlist comes later
            for (const QString& s : std::exchange(later.files, {}))
                if (right)
                    p->addSubtitle(s);
        });
        QObject::connect(p, &MpvPlayer::failed, q, [this, p, here] {
            if (later.next && !(p->loading() && here()))
                later.files.clear();
        });
    }
    later.film = film;
    later.files = subtitles;
    later.next = next;
}

// True when a film started.
bool App::Private::openSorted(const Items& items, Open how) {
    MpvPlayer* p = MpvPlayer::instance();
    const bool idle = (!p->hasMedia() && !p->loading()) || p->ended();
    const bool add = how == Open::Add ? p->hasMedia() || !p->playlist().isEmpty() : how == Open::Queue && !idle;
    if (!items.subtitles.isEmpty() && !items.media.isEmpty())
        addLater(items.media.first(), items.subtitles, !add);
    if (!items.media.isEmpty()) {
        const bool starts = !add || !p->hasMedia();
        if (add) {
            if (!p->hasMedia()) // a list that was stopped: it goes on with the new ones
                Session::instance()->ownMediaChosen();
            p->openMany(items.media, true);
            q->toast(items.media.size() == 1 ? App::tr("Added to the playlist")
                                             : App::tr("%1 files added to the playlist").arg(items.media.size()), "good");
        } else {
            const int before = Control::instance()->opens();
            Control::instance()->open(items.media.first());
            started += Control::instance()->opens() - before;
            if (items.media.size() > 1)
                p->openMany(items.media.mid(1), true);
        }
        return starts;
    }
    if (!items.subtitles.isEmpty()) {
        if (p->loading())
            addLater(p->path(), items.subtitles, true);
        else if (p->hasMedia())
            for (const QString& s : items.subtitles)
                p->addSubtitle(s);
        else
            q->toast(App::tr("Open a film first, then add its subtitles."), "warn");
        return false;
    }
    if (!items.gone.isEmpty())
        q->toast(App::tr("“%1” isn't there any more. It may have been moved, or its drive is not connected.")
                     .arg(QFileInfo(items.gone[0]).fileName()), "bad");
    else if (!items.pictures.isEmpty())
        q->toast(App::tr("Drop pictures on the chat to send them."));
    else if (!items.other.isEmpty())
        q->toast(App::tr("SyncPlay can't play that. Try a video or audio file."), "warn");
    else
        q->toast(App::tr("There are no videos in that folder."), "warn");
    return false;
}

void App::dropped(const QList<QUrl>& urls, bool toChat) {
    QStringList paths, links;
    for (const QUrl& u : urls) {
        if (u.isLocalFile())
            paths << QDir::toNativeSeparators(u.toLocalFile());
        else
            (u.scheme() == QLatin1String("syncplay") ? links : paths) << u.toString(QUrl::FullyEncoded);
    }
    openArguments(links); // invites ask first, wherever they come from
    if (!toChat)
        return d->open(paths, Private::Open::Replace);
    for (const QString& p : paths)
        p.contains(QLatin1String("://")) ? Session::instance()->chat()->send(p) : Session::instance()->chat()->sendFile(p);
}

void App::Private::pick(FileDialogs::Request r, std::function<void(QStringList)> done) {
    if (test) { // no dialog may appear; tests say what the user would have picked
        const QStringList picked = qEnvironmentVariable("SYNCPLAY_TEST_PICK").split('|', Qt::SkipEmptyParts);
        if (!picked.isEmpty())
            QTimer::singleShot(0, q, [done, picked] { done(picked); });
        return;
    }
    FileDialogs::open(NativeWindow::instance().hwnd(), r, std::move(done));
}

// Windows remembers the last folder for each of these.
static constexpr GUID kPickMedia{0x5f1d0a51, 0x5a3e, 0x4c5b, {0x9d, 0x21, 0x53, 0x50, 0x32, 0x00, 0x00, 0x01}};
static constexpr GUID kPickSubtitle{0x5f1d0a51, 0x5a3e, 0x4c5b, {0x9d, 0x21, 0x53, 0x50, 0x32, 0x00, 0x00, 0x02}};
static constexpr GUID kPickFile{0x5f1d0a51, 0x5a3e, 0x4c5b, {0x9d, 0x21, 0x53, 0x50, 0x32, 0x00, 0x00, 0x03}};
static constexpr GUID kPickShader{0x5f1d0a51, 0x5a3e, 0x4c5b, {0x9d, 0x21, 0x53, 0x50, 0x32, 0x00, 0x00, 0x04}};
static constexpr GUID kPickFolder{0x5f1d0a51, 0x5a3e, 0x4c5b, {0x9d, 0x21, 0x53, 0x50, 0x32, 0x00, 0x00, 0x05}};
static constexpr GUID kPickAudio{0x5f1d0a51, 0x5a3e, 0x4c5b, {0x9d, 0x21, 0x53, 0x50, 0x32, 0x00, 0x00, 0x06}};

void App::pickMedia(bool addToPlaylist) {
    FileDialogs::Request r;
    r.title = addToPlaylist ? tr("Add to the playlist") : tr("Open a film");
    r.filters = {{tr("Videos and audio"), kVideoTypes + ';' + kAudioTypes}, {tr("All files"), "*.*"}};
    r.many = true;
    r.remember = kPickMedia;
    d->pick(r, [this, addToPlaylist](const QStringList& paths) {
        d->open(paths, addToPlaylist ? Private::Open::Add : Private::Open::Replace);
    });
}

// Subtitles and extra sound usually lie beside the film.
void App::Private::pickForFilm(FileDialogs::Request r, std::function<void(QString)> done) {
    const QString film = MpvPlayer::instance()->path();
    if (!film.contains(QLatin1String("://"))) {
        r.startIn = QFileInfo(film).path();
        r.alwaysStartThere = true;
    }
    pick(r, [done = std::move(done)](const QStringList& paths) { done(paths.first()); });
}

void App::pickSubtitle() {
    if (!MpvPlayer::instance()->hasMedia())
        return toast(tr("Open a film first, then add its subtitles."), QStringLiteral("warn"));
    FileDialogs::Request r;
    r.title = tr("Add subtitles");
    r.filters = {{tr("Subtitles"), kSubtitleTypes}, {tr("All files"), "*.*"}};
    r.remember = kPickSubtitle;
    d->pickForFilm(r, [](const QString& path) { MpvPlayer::instance()->addSubtitle(path); });
}

void App::pickAudio() {
    if (!MpvPlayer::instance()->hasMedia())
        return toast(tr("Open a film first, then add its sound."), QStringLiteral("warn"));
    FileDialogs::Request r;
    r.title = tr("Add sound");
    r.filters = {{tr("Sound"), kSoundTypes}, {tr("All files"), "*.*"}};
    r.remember = kPickAudio;
    d->pickForFilm(r, [](const QString& path) { MpvPlayer::instance()->addExternalAudio(path); });
}

void App::pickChatFile() {
    FileDialogs::Request r;
    r.title = tr("Send a file");
    r.filters = {{tr("All files"), "*.*"}};
    r.many = true;
    r.remember = kPickFile;
    d->pick(r, [](const QStringList& paths) {
        for (const QString& p : paths)
            Session::instance()->chat()->sendFile(p);
    });
}

void App::pickShader() {
    FileDialogs::Request r;
    r.title = tr("Add a shader");
    r.filters = {{tr("Shaders"), "*.glsl;*.hook"}, {tr("All files"), "*.*"}};
    r.many = true;
    r.remember = kPickShader;
    d->pick(r, [](const QStringList& paths) { Settings::instance()->setShaders(Settings::instance()->shaders() + paths); });
}

void App::pickScreenshotFolder() {
    FileDialogs::Request r;
    r.title = tr("Where to save screenshots");
    r.folder = true;
    r.remember = kPickFolder;
    r.startIn = Settings::instance()->screenshotDir();
    d->pick(r, [](const QStringList& paths) { Settings::instance()->setScreenshotDir(paths.first()); });
}

// --- Clipboard and links ----------------------------------------------------------------------------------

void App::copyText(const QString& text) {
    if (d->test)
        d->testClipboard = text;
    else
        QGuiApplication::clipboard()->setText(text);
}

QString App::clipboardText() const { return d->test ? d->testClipboard : QGuiApplication::clipboard()->text(); }

bool App::pasteImageToChat() {
    const QMimeData* data = d->test ? nullptr : QGuiApplication::clipboard()->mimeData();
    if (!data)
        return false;
    // Files copied in Explorer.
    QStringList pictures;
    for (const QUrl& u : data->urls())
        if (u.isLocalFile() && Links::isImage(u.toLocalFile()))
            pictures << u.toLocalFile();
    for (const QString& p : pictures)
        Session::instance()->chat()->sendFile(p);
    if (!pictures.isEmpty())
        return true;
    // Word and browsers put a picture of the text beside the text; then the text is meant.
    if (!data->hasImage() || data->hasText())
        return false;
    const QImage image = qvariant_cast<QImage>(data->imageData());
    if (image.isNull())
        return false;
    d->sendImage(image);
    return true;
}

void App::Private::sendImage(const QImage& image) {
    std::thread([this, image, dir = Settings::dataDir() + "/outbox"] {
        QDir().mkpath(dir);
        const QString base = dir + '/' + App::tr("Picture") + QDateTime::currentDateTime().toString(" yyyy-MM-dd HH.mm.ss");
        QString path = base + ".png";
        bool ok = image.save(path, "PNG", 60);
        if (ok && QFileInfo(path).size() > (3 << 20) && !image.hasAlphaChannel()) { // photos
            QFile::remove(path);
            path = base + ".jpg";
            ok = image.save(path, "JPG", 90);
        }
        if (qApp)
            QMetaObject::invokeMethod(q, [this, ok, path] {
                if (ok)
                    Session::instance()->chat()->sendFile(path);
                else
                    q->toast(App::tr("The picture couldn't be saved. Check that the disk isn't full."), "bad");
            }, Qt::QueuedConnection);
    }).detach();
}

void App::openLink(const QString& url) {
    if (Links::isWebLink(url) && !d->test)
        ShellTools::openUrl(url.trimmed());
}

void App::showInFolder(const QString& path) {
    if (!path.isEmpty() && !path.contains(QLatin1String("://")) && !d->test)
        ShellTools::showInFolder(path);
}

void App::openPath(const QString& path) {
    if (path.isEmpty() || path.contains(QLatin1String("://")) || d->test)
        return;
    // Anything that could run code is only shown, so the user decides in Explorer.
    Links::isSafeToOpen(path) ? ShellTools::openFile(path) : ShellTools::showInFolder(path);
}

void App::openLogFolder() { showInFolder(Settings::dataDir()); }

// --- Open with ---------------------------------------------------------------------------------------------

bool App::openWithRegistered() const {
    if (d->test)
        return Settings::instance()->showInOpenWith();
    if (!d->openWith)
        d->openWith = ShellTools::openWithRegistered();
    return *d->openWith;
}

void App::setOpenWithRegistered(bool on) {
    Settings::instance()->setShowInOpenWith(on);
    if (!d->test)
        ShellTools::registerOpenWith(on);
    d->openWith = on;
    emit openWithChanged();
}

// --- Updates ------------------------------------------------------------------------------------------------

QString App::updateVersion() const { return d->release.version; }
bool App::updateBusy() const { return d->busy; }
double App::updateProgress() const { return d->progress; }

void App::checkForUpdates() { d->look(true); }

void App::Private::look(bool asked) {
    // In test mode only against a server on this PC.
    const QString fake = qEnvironmentVariable("SYNCPLAY_UPDATE_URL");
    const bool local = QHostAddress(QUrl(fake).host()).isLoopback();
    if (checking || busy || (test && !local))
        return;
    if (!updater)
        updater = std::make_unique<Updater>(test ? fake : QString::fromLatin1(Updater::kApi), Settings::dataDir() + "/update",
                                            q->version());
    checking = true;
    updater->check([this, asked](bool ok, const Updater::Release& found) {
        checking = false;
        if (ok && !busy) {
            const bool news = found.version != release.version && !found.version.isEmpty();
            release = found;
            emit q->updateChanged();
            if (news && !asked)
                q->toast(App::tr("SyncPlay %1 is ready to install. See Settings, App.").arg(found.version));
        }
        if (asked && !ok)
            q->toast(App::tr("Couldn't look for updates. Check your internet connection."), "bad");
        else if (asked && found.version.isEmpty())
            q->toast(App::tr("You have the newest version."), "good");
    });
}

void App::installUpdate() {
    if (d->busy || d->release.version.isEmpty())
        return;
    if (d->release.installerUrl.isEmpty()) // nothing we could check, so the user fetches it
        return openLink(QString::fromLatin1(kReleasePage));
    d->busy = true;
    d->progress = 0;
    emit updateChanged();
    const auto finish = [this](const QString& error) {
        d->busy = false;
        d->progress = 0;
        emit updateChanged();
        if (!error.isEmpty())
            toast(error, QStringLiteral("bad"));
    };
    d->updater->download(d->release, [this](double p) { d->progress = p; emit updateChanged(); },
                         [this, finish](const QString& file, const QString& error) {
        if (file.isEmpty())
            return finish(error);
        d->progress = 1;
        emit updateChanged();
        // Windows asks for permission here and waits for the answer.
        std::thread([this, finish, file, sum = d->release.sha256] {
            const QString result = Updater::run(file, sum, d->test ? [](const QString&) { return 0UL; }
                                                                   : std::function<unsigned long(const QString&)>());
            QMetaObject::invokeMethod(this, [finish, result] {
                if (result == QLatin1String("cancelled"))
                    return finish(tr("The update was not installed. You can try again any time."));
                finish(result);
                if (result.isEmpty())
                    QCoreApplication::quit(); // the installer waits for us, then starts the new version
            }, Qt::QueuedConnection);
        }).detach();
    });
}

// --- yt-dlp ---------------------------------------------------------------------------------------------------

QString App::ytDlpState() const { return d->ytDlpState; }
double App::ytDlpProgress() const { return d->ytDlpProgress; }

QString App::ytDlpVersion() const {
    if (!d->ytDlpAsked) {
        d->ytDlpAsked = true;
        std::thread([this] {
            const QString exe = PlayerUtil::findYtDlp(false), version = exe.isEmpty() ? QString() : YtDlp::versionOf(exe);
            QMetaObject::invokeMethod(const_cast<App*>(this), [this, version] {
                if (version.isEmpty() || d->ytDlpState != QLatin1String("idle")) // an update knows it better
                    return;
                d->ytDlpVersion = version;
                emit const_cast<App*>(this)->ytDlpChanged();
            }, Qt::QueuedConnection);
        }).detach();
    }
    return d->ytDlpVersion;
}

void App::updateYtDlp() {
    // In test mode only from a server on this PC.
    const QString fake = qEnvironmentVariable("SYNCPLAY_YTDLP_URL");
    if (d->ytDlpState == QLatin1String("busy") || (d->test && !QHostAddress(QUrl(fake).host()).isLoopback()))
        return;
    d->ytDlpState = QStringLiteral("busy");
    d->ytDlpProgress = 0;
    emit ytDlpChanged();
    std::thread([this, source = d->test ? fake : QString::fromLatin1(YtDlp::kSource), folder = Settings::dataDir() + "/tools"] {
        const YtDlp::Result r = YtDlp::update(source, folder, PlayerUtil::findYtDlp(false), [this](double p) {
            QMetaObject::invokeMethod(this, [this, p] {
                d->ytDlpProgress = p;
                emit ytDlpChanged();
            }, Qt::QueuedConnection);
        });
        QMetaObject::invokeMethod(this, [this, r] {
            d->ytDlpState = !r.error.isEmpty() ? QStringLiteral("error") : r.same ? QStringLiteral("newest") : QStringLiteral("done");
            d->ytDlpProgress = 0;
            if (!r.version.isEmpty())
                d->ytDlpVersion = r.version;
            emit ytDlpChanged();
            if (!r.error.isEmpty())
                toast(r.error, QStringLiteral("bad"));
            else
                toast(r.same ? tr("You have the newest yt-dlp.") : tr("yt-dlp %1 is ready.").arg(r.version), QStringLiteral("good"));
        }, Qt::QueuedConnection);
    }).detach();
}

// --- Messages -------------------------------------------------------------------------------------------------

void App::notifyMessage(const QString&, const QString&) {
    if (d->test || !m_window || m_window->isActive())
        return;
    ShellTools::flashTaskbar(NativeWindow::instance().hwnd());
    if (Settings::instance()->chatSound())
        ShellTools::playMessageSound();
}

void App::toast(const QString& text, const QString& kind) {
    if (text.isEmpty())
        return;
    if (QThread::currentThread() != thread())
        QMetaObject::invokeMethod(this, [this, text, kind] { emit toastRequested(text, kind); }, Qt::QueuedConnection);
    else
        emit toastRequested(text, kind);
}

QString App::formatTime(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0)
        seconds = 0;
    const qint64 s = qint64(std::min(seconds, 1e9));
    const auto two = [](qint64 v) { return QStringLiteral("%1").arg(v, 2, 10, QLatin1Char('0')); };
    return s >= 3600 ? QStringLiteral("%1:%2:%3").arg(s / 3600).arg(two(s / 60 % 60), two(s % 60))
                     : QStringLiteral("%1:%2").arg(s / 60).arg(two(s % 60));
}

QString App::fileSize(double bytes) const {
    if (!std::isfinite(bytes) || bytes < 0)
        return {};
    if (bytes < 1024)
        return tr("%1 bytes").arg(int(bytes));
    static const char* units[] = {"KB", "MB", "GB", "TB"};
    int u = 0;
    for (bytes /= 1024; bytes >= 1000 && u < 3; ++u)
        bytes /= 1024;
    return QStringLiteral("%1 %2").arg(QString::number(bytes, 'f', bytes < 10 ? 1 : 0), QLatin1String(units[u]));
}
