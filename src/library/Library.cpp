#include "Library.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QThreadPool>
#include <QTimer>
#include <thread>

#include "LibraryStore.h"
#include "MpvPlayer.h"
#include "PeerModel.h"
#include "Session.h"
#include "Settings.h"

namespace {
QThreadPool& worker() { // one at a time, so writes keep their order
    static auto* pool = [] { auto* p = new QThreadPool; p->setMaxThreadCount(1); return p; }();
    return *pool;
}
} // namespace

struct Library::Private {
    explicit Private(Library* owner) : q(owner), store(Settings::dataDir()) {}

    Library* q;
    LibraryStore store;
    QList<LibraryItem> rows; // what the model shows
    QVariantMap latest;
    QTimer saveTimer, tick, settle;
    QElapsedTimer sinceCheck;
    std::shared_ptr<std::atomic<bool>> checking = std::make_shared<std::atomic<bool>>(false);

    // The film that is open now.
    QString current;          // its path, "" = none or not kept
    double at = 0;            // the last position that counted, for when it closes
    bool metSomeone = false;  // names of this viewing replace those of the last one
    int tries = 0;            // for a good picture
    double nextTry = 0;
    bool grabbing = false;

    LibraryItem* playing() { return current.isEmpty() ? nullptr : store.find(current); }
    QVariantMap toMap(const LibraryItem& i) const;
    void refresh();
    void save() { if (!saveTimer.isActive()) saveTimer.start(); }
    void writeNow() { saveTimer.stop(); worker().start([s = store.snapshot()] { s.write(); }); }
    void checkMissing();
    void connectPlayer();
    void mediaChanged();
    bool steady() const;
    void note();
    void noteFriends();
    void tryPicture();
};

Library::Library(QObject* parent) : QAbstractListModel(parent), d(new Private(this)) {
    if (!d->store.load())
        if (const QJsonArray old = Settings::v1Config().value("recentMedia").toArray(); !old.isEmpty()) {
            d->store.importV1(old);
            d->writeNow();
        }
    d->rows.clear();
    d->refresh();
    d->saveTimer.setSingleShot(true);
    d->saveTimer.setInterval(2000);
    connect(&d->saveTimer, &QTimer::timeout, this, [this] { d->writeNow(); });
    // Every 5 seconds, so a crash or power cut loses nothing. Runs only while a film does.
    d->tick.setInterval(5000);
    connect(&d->tick, &QTimer::timeout, this, [this] { d->note(); d->tryPicture(); });
    // Paused, there is no beat: a jump is noted when it has landed.
    d->settle.setSingleShot(true);
    d->settle.setInterval(400);
    connect(&d->settle, &QTimer::timeout, this, [this] { d->note(); });
    // Home needs only the list; the player can wait until the window is up.
    QMetaObject::invokeMethod(this, [this] { d->connectPlayer(); d->checkMissing(); }, Qt::QueuedConnection);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState s) {
        if (s == Qt::ApplicationActive)
            d->checkMissing(); // a drive was plugged in, a file came back
    });
}

Library::~Library() = default;

Library* Library::instance() {
    static auto* s = new Library;
    return s;
}

Library* Library::create(QQmlEngine*, QJSEngine*) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

void Library::flush() {
    d->note();
    d->saveTimer.stop();
    worker().waitForDone();
    d->store.snapshot().write();
}

// --- Model ------------------------------------------------------------------------------------------

int Library::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(d->rows.size()); }

QVariant Library::data(const QModelIndex& index, int role) const {
    if (index.row() < 0 || index.row() >= d->rows.size())
        return {};
    const LibraryItem& i = d->rows[index.row()];
    switch (role) {
    case Qt::DisplayRole:
    case TitleRole: return i.title;
    case PathRole: return i.path;
    case PositionRole: return i.position;
    case DurationRole: return i.duration;
    case ProgressRole: return i.progress();
    case LeftTextRole: return i.leftText();
    case PosterRole: return i.picture.isEmpty() ? QString() : QUrl::fromLocalFile(d->store.posterPath(i)).toString();
    case IsStreamRole: return i.stream;
    case MissingRole: return i.missing;
    case WithRole: return i.withText();
    default: return {};
    }
}

QHash<int, QByteArray> Library::roleNames() const {
    return {{PathRole, "path"}, {TitleRole, "title"}, {PositionRole, "position"}, {DurationRole, "duration"},
            {ProgressRole, "progress"}, {LeftTextRole, "leftText"}, {PosterRole, "poster"}, {IsStreamRole, "isStream"},
            {MissingRole, "missing"}, {WithRole, "watchedWith"}};
}

QVariantMap Library::latest() const { return d->latest; }

QVariantMap Library::Private::toMap(const LibraryItem& i) const {
    const auto url = [](const QString& file) { return file.isEmpty() || !QFile::exists(file) ? QString() : QUrl::fromLocalFile(file).toString(); };
    return {{"path", i.path}, {"title", i.title}, {"position", i.position}, {"duration", i.duration},
            {"progress", i.progress()}, {"leftText", i.leftText()}, {"poster", url(store.posterPath(i))},
            {"backdrop", url(store.backdropPath(i))}, {"isStream", i.stream}, {"missing", i.missing}, {"watchedWith", i.withText()}};
}

// Brings the model to the store's state with the smallest changes, so the UI can animate.
void Library::Private::refresh() {
    QList<LibraryItem> now;
    for (const LibraryItem& i : store.items())
        if (i.worthShowing())
            now << i;
    const qsizetype before = rows.size();
    for (int i = 0; i < now.size(); ++i) {
        const QString key = now[i].key();
        int from = i;
        while (from < rows.size() && rows[from].key() != key)
            ++from;
        if (from == rows.size()) {
            q->beginInsertRows({}, i, i);
            rows.insert(i, now[i]);
            q->endInsertRows();
            continue;
        }
        if (from != i) {
            q->beginMoveRows({}, from, from, {}, i);
            rows.move(from, i);
            q->endMoveRows();
        }
        const LibraryItem& a = rows[i];
        const LibraryItem& b = now[i];
        if (a.position != b.position || a.duration != b.duration || a.title != b.title || a.picture != b.picture ||
            a.missing != b.missing || a.with != b.with || a.watched != b.watched) {
            rows[i] = b;
            emit q->dataChanged(q->index(i), q->index(i));
        }
    }
    if (rows.size() > now.size()) {
        q->beginRemoveRows({}, int(now.size()), int(rows.size()) - 1);
        rows.resize(now.size());
        q->endRemoveRows();
    }
    // The big picture on Home should be something that can be played.
    const LibraryItem* first = nullptr;
    for (const LibraryItem& i : rows)
        if (!i.missing) {
            first = &i;
            break;
        }
    if (!first && !rows.isEmpty())
        first = &rows.first();
    const QVariantMap newest = first ? toMap(*first) : QVariantMap();
    if (std::exchange(latest, newest) != newest || before != rows.size())
        emit q->countChanged();
}

void Library::remove(int row) {
    if (row < 0 || row >= d->rows.size())
        return;
    d->store.remove(d->rows[row].key());
    d->refresh();
    d->save();
}

void Library::undoRemove() {
    if (!d->store.undoRemove())
        return;
    d->refresh();
    d->save();
}

void Library::clear() {
    d->store.clear();
    d->refresh();
    d->save();
}

double Library::resumePosition(const QString& path) const {
    const LibraryItem* i = d->store.find(path);
    return i ? i->resumeAt() : -1;
}

QString Library::posterFile(const QString& path) const {
    const LibraryItem* i = d->store.find(path);
    return i ? d->store.posterPath(*i) : QString();
}

// --- Files that are gone -------------------------------------------------------------------------------

void Library::Private::checkMissing() {
    if ((sinceCheck.isValid() && sinceCheck.elapsed() < 10000) || checking->exchange(true))
        return;
    sinceCheck.start();
    QStringList paths;
    for (const LibraryItem& i : store.items())
        if (!i.stream)
            paths << i.path;
    // One dead network share can take half a minute to answer; never wait for it, not even at exit.
    std::thread([paths, busy = checking] {
        for (const QString& path : paths) {
            const bool missing = !QFileInfo::exists(path);
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(app, [path, missing] {
                    Private* d = Library::instance()->d.get();
                    if (LibraryItem* i = d->store.find(path); i && i->missing != missing) {
                        i->missing = missing;
                        d->refresh();
                    }
                }, Qt::QueuedConnection);
        }
        *busy = false;
    }).detach();
}

// --- The film being watched ------------------------------------------------------------------------------

void Library::Private::connectPlayer() {
    MpvPlayer* p = MpvPlayer::instance();
    connect(p, &MpvPlayer::mediaChanged, q, [this] { mediaChanged(); });
    connect(p, &MpvPlayer::fileLoaded, q, [this] { mediaChanged(); });
    connect(p, &MpvPlayer::playingChanged, q, [this, p] {
        if (p->playingNow())
            tick.start();
        else {
            tick.stop();
            note();
            settle.start();
        }
    });
    connect(p, &MpvPlayer::endedChanged, q, [this, p] {
        if (LibraryItem* i = p->ended() ? playing() : nullptr; i && i->duration > 0) {
            i->position = i->duration;
            i->watched = std::max(i->watched, QDateTime::currentMSecsSinceEpoch());
            refresh();
            save();
        }
    });
    connect(p, &MpvPlayer::positionChanged, q, [this, p] {
        if (steady())
            at = p->position();
        if (!p->playingNow() && !current.isEmpty())
            settle.start();
        // The first picture should not wait for the 5 second beat.
        if (tries == 0 && p->position() >= nextTry)
            tryPicture();
    });
    connect(Session::instance(), &Session::peopleChanged, q, [this] { noteFriends(); });
    mediaChanged();
}

void Library::Private::mediaChanged() {
    MpvPlayer* p = MpvPlayer::instance();
    const QString path = p->hasMedia() ? p->path() : QString();
    if (path == current) { // the title arrived, or nothing of interest
        if (LibraryItem* i = playing(); i && !p->title().isEmpty() && i->title != p->title()) {
            i->title = p->title();
            refresh();
            save();
        }
        return;
    }
    if (LibraryItem* i = playing(); i && at > 5 && !i->finished())
        i->position = at;
    settle.stop();
    at = 0;
    current = path;
    metSomeone = false;
    tries = 0;
    nextTry = 0;
    if (!path.isEmpty() && !store.opened(path, p->title(), QDateTime::currentMSecsSinceEpoch()))
        current.clear();
    if (p->playingNow())
        tick.start();
    noteFriends();
    refresh();
    save();
}

// While a film opens or a stream reconnects the player stands at 0:00; that is not where we are.
bool Library::Private::steady() const {
    const MpvPlayer* p = MpvPlayer::instance();
    return p->hasMedia() && p->path() == current && !p->loading() && !p->recovering() && !p->isSeeking() && !p->ended();
}

void Library::Private::note() {
    MpvPlayer* p = MpvPlayer::instance();
    LibraryItem* i = playing();
    if (!i)
        return;
    if (!steady()) {
        if (p->isSeeking() && !p->playingNow())
            settle.start();
        return;
    }
    if (const double duration = p->mediaDuration(); duration > 0.01)
        i->duration = duration;
    if (const double position = p->position(); position > 5)
        i->position = position;
    i->watched = std::max(i->watched, QDateTime::currentMSecsSinceEpoch());
    refresh();
    save();
}

void Library::Private::noteFriends() {
    LibraryItem* i = playing();
    if (!i || !Session::instance()->active())
        return;
    QStringList names = metSomeone ? i->with : QStringList();
    for (const Peer& peer : Session::instance()->peers()->peers())
        if (!peer.isSelf && !peer.name.isEmpty() && !names.contains(peer.name) && names.size() < 12)
            names << peer.name;
    if (names.isEmpty() || names == i->with)
        return;
    metSomeone = true;
    i->with = names;
    refresh();
    save();
}

void Library::Private::tryPicture() {
    MpvPlayer* p = MpvPlayer::instance();
    LibraryItem* i = playing();
    if (!i || grabbing || !p->hasVideo() || p->loading() || p->isSeeking() || tries >= 12)
        return;
    const double at = p->position(), duration = p->mediaDuration();
    if (nextTry == 0) // past the logos of a film, but still inside a short clip
        nextTry = duration > 0 ? std::clamp(duration * .02, 1.0, 40.0) : 15;
    if (at < nextTry || p->ended())
        return;
    // A decent picture is enough; look on only while it is poor or this is a new viewing.
    if (tries > 0 && i->pictureScore > .55)
        return;
    ++tries;
    nextTry = at + 5 * tries;
    grabbing = true;
    p->grabFrame(QSize(1920, 1080), [this, path = current, best = tries == 1 ? 0.0 : i->pictureScore](QImage frame) {
        grabbing = false;
        if (frame.isNull())
            return;
        worker().start([this, path, best, frame, folder = Settings::dataDir()] {
            const double score = LibraryStore::score(frame);
            if (score < .12 || score <= best)
                return;
            const QString name = LibraryStore::savePicture(folder, LibraryStore::keyOf(path), frame);
            if (name.isEmpty() || !qApp)
                return;
            QMetaObject::invokeMethod(qApp, [this, path, name, score] {
                if (LibraryItem* i = store.find(path)) {
                    i->picture = name;
                    i->pictureScore = score;
                    refresh();
                    save();
                }
            }, Qt::QueuedConnection);
        });
    });
}
