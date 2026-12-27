#include "LibraryStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutex>
#include <QSaveFile>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <cmath>

#include "Links.h"

namespace {
QMutex g_writeMutex;

QString tr(const char* text, const char* note = nullptr, int n = -1) {
    return QCoreApplication::translate("Library", text, note, n);
}
double number(const QJsonValue& v) {
    const double d = v.toDouble();
    return std::isfinite(d) && d > 0 ? d : 0;
}
void sortNewest(QList<LibraryItem>& items) {
    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.watched > b.watched; });
}
} // namespace

// --- One entry ---------------------------------------------------------------------------------

QString LibraryItem::key() const { return LibraryStore::keyOf(path); }

double LibraryItem::progress() const { return duration > 0 ? std::clamp(position / duration, 0.0, 1.0) : 0; }

bool LibraryItem::finished() const { return duration > 0 && (progress() > .97 || duration - position < 8); }

bool LibraryItem::worthShowing() const {
    // Short clips count as started sooner than films.
    return !finished() && position >= (duration > 0 ? std::min(30.0, duration * .1) : 30.0);
}

double LibraryItem::resumeAt() const { return position > 5 && !finished() ? position : -1; }

QString LibraryItem::leftText() const {
    if (duration <= 0)
        return stream ? tr("Stream") : QString();
    const int minutes = int(std::ceil((duration - position) / 60));
    if (minutes <= 1)
        return tr("1 minute left");
    if (minutes < 60)
        return tr("%1 minutes left").arg(minutes);
    const QString hours = minutes / 60 == 1 ? tr("1 hour") : tr("%1 hours").arg(minutes / 60);
    const int rest = minutes % 60;
    if (rest == 0)
        return tr("%1 left", "1 hour").arg(hours);
    return tr("%1 %2 left", "1 hour, 20 minutes").arg(hours, rest == 1 ? tr("1 minute") : tr("%1 minutes").arg(rest));
}

QString LibraryItem::withText() const {
    if (with.isEmpty())
        return {};
    if (with.size() == 1)
        return with[0];
    if (with.size() == 2)
        return tr("%1 and %2", "two names").arg(with[0], with[1]);
    return with.size() == 3 ? tr("%1, %2 and %3").arg(with[0], with[1], with[2])
                            : tr("%1, %2 and %3 others").arg(with[0], with[1]).arg(with.size() - 2);
}

// --- Paths and titles ----------------------------------------------------------------------------

bool LibraryStore::canReopen(const QString& path) {
    if (path.contains(QLatin1String("://")))
        return Links::isStreamUrl(path);
    return QDir::isAbsolutePath(path) && !path.startsWith(QLatin1String("\\\\.\\"));
}

QString LibraryStore::keyOf(const QString& path) {
    const QString p = path.trimmed();
    return p.contains(QLatin1String("://")) ? Links::withoutSecrets(p) : QDir::cleanPath(QDir::fromNativeSeparators(p)).toLower();
}

QString LibraryStore::titleOf(const QString& path) {
    if (!path.contains(QLatin1String("://"))) {
        const QString name = QFileInfo(path).completeBaseName();
        return name.isEmpty() ? QFileInfo(path).fileName() : name;
    }
    const QUrl url(path);
    QString name = url.path(QUrl::FullyDecoded);
    while (name.endsWith('/'))
        name.chop(1);
    name = name.section('/', -1);
    if (const QString suffix = QFileInfo(name).suffix(); !suffix.isEmpty() && suffix.size() <= 5)
        name.chop(suffix.size() + 1);
    return name.isEmpty() ? url.host() : name;
}

// --- The list --------------------------------------------------------------------------------------

LibraryItem* LibraryStore::find(const QString& path) {
    const QString key = keyOf(path);
    for (LibraryItem& i : m_items)
        if (i.key() == key)
            return &i;
    return nullptr;
}

LibraryItem* LibraryStore::opened(const QString& path, const QString& title, qint64 now) {
    if (!canReopen(path))
        return nullptr;
    LibraryItem item;
    if (LibraryItem* old = find(path)) {
        item = *old;
        m_items.removeAt(old - m_items.data());
    }
    item.path = Links::withoutSecrets(path);
    if (!title.isEmpty())
        item.title = Links::withoutSecrets(title);
    if (item.title.isEmpty())
        item.title = titleOf(item.path);
    item.stream = path.contains(QLatin1String("://"));
    item.watched = std::max(now, m_items.isEmpty() ? 0 : m_items.first().watched + 1);
    item.missing = false;
    m_removed.remove(item.key());
    m_items.prepend(item);
    while (m_items.size() > kMaxItems)
        m_items.removeLast();
    return &m_items.first();
}

void LibraryStore::remove(const QString& key) {
    for (qsizetype i = 0; i < m_items.size(); ++i)
        if (m_items[i].key() == key) {
            m_undo = {m_items.takeAt(i)};
            m_removed.insert(key, std::max(QDateTime::currentMSecsSinceEpoch(), m_undo[0].watched));
            return;
        }
}

void LibraryStore::clear() {
    if (m_items.isEmpty())
        return;
    m_undo = std::exchange(m_items, {});
    for (const LibraryItem& i : m_undo)
        m_removed.insert(i.key(), std::max(QDateTime::currentMSecsSinceEpoch(), i.watched));
}

bool LibraryStore::undoRemove() {
    if (m_undo.isEmpty())
        return false;
    for (const LibraryItem& i : std::exchange(m_undo, {})) {
        if (!find(i.path))
            m_items << i;
        m_removed.remove(i.key());
    }
    sortNewest(m_items);
    return true;
}

// --- Files -----------------------------------------------------------------------------------------

QList<LibraryItem> LibraryStore::read(const QString& folder, bool* found) {
    QList<LibraryItem> items;
    QFile f(folder + "/library.json");
    const bool open = f.open(QIODevice::ReadOnly) && f.size() < (8 << 20);
    const QJsonDocument doc = open ? QJsonDocument::fromJson(f.readAll()) : QJsonDocument();
    if (found)
        *found = doc.isObject();
    QSet<QString> seen;
    for (const QJsonValue& v : doc.object().value("items").toArray()) {
        const QJsonObject o = v.toObject();
        LibraryItem i;
        i.path = o.value("path").toString();
        i.title = o.value("title").toString().left(300);
        i.duration = number(o.value("duration"));
        i.position = number(o.value("position"));
        i.watched = qint64(number(o.value("watched")));
        for (const QJsonValue& name : o.value("with").toArray())
            if (name.isString() && i.with.size() < 12)
                i.with << name.toString().left(64);
        // A name we made ourselves, never a path.
        i.picture = o.value("picture").toString();
        if (i.picture != QFileInfo(i.picture).fileName() || !i.picture.endsWith(QLatin1String(".jpg")))
            i.picture.clear();
        i.pictureScore = number(o.value("pictureScore"));
        i.stream = i.path.contains(QLatin1String("://"));
        if (!canReopen(i.path) || seen.contains(i.key()) || items.size() >= kMaxItems)
            continue;
        if (i.title.isEmpty())
            i.title = titleOf(i.path);
        seen.insert(i.key());
        items << i;
    }
    sortNewest(items);
    return items;
}

bool LibraryStore::load() {
    bool found = false;
    m_items = read(m_folder, &found);
    return found;
}

void LibraryStore::importV1(const QJsonArray& recents) {
    for (const QJsonValue& v : recents) {
        const QJsonObject o = v.toObject();
        LibraryItem i;
        i.path = Links::withoutSecrets(o.value("path").toString());
        if (!canReopen(i.path) || find(i.path))
            continue;
        i.title = Links::withoutSecrets(o.value("title").toString());
        if (i.title.isEmpty() || i.title == i.path)
            i.title = titleOf(i.path);
        i.duration = number(o.value("duration"));
        i.position = number(o.value("position"));
        i.watched = qint64(number(o.value("lastWatched")) * 1000);
        i.stream = i.path.contains(QLatin1String("://"));
        m_items << i;
    }
    sortNewest(m_items);
}

bool LibraryStore::Snapshot::write() const {
    QMutexLocker lock(&g_writeMutex);
    QList<LibraryItem> all = items;
    QHash<QString, qsizetype> mine;
    for (qsizetype i = 0; i < items.size(); ++i)
        mine.insert(items[i].key(), i);
    for (LibraryItem other : LibraryStore::read(folder)) {
        const qsizetype at = mine.value(other.key(), -1);
        if (at < 0) {
            if (other.watched > removed.value(other.key(), -1))
                all << other;
            continue;
        }
        LibraryItem& own = all[at];
        if (other.watched > own.watched)
            std::swap(own, other);
        if (own.picture.isEmpty()) {
            own.picture = other.picture;
            own.pictureScore = other.pictureScore;
        }
    }
    sortNewest(all);
    all = all.mid(0, kMaxItems);

    QJsonArray list;
    QSet<QString> posters, backdrops;
    for (const LibraryItem& i : all) {
        QJsonObject o{{"path", i.path}, {"title", i.title}, {"position", std::round(i.position * 10) / 10},
                      {"duration", std::round(i.duration * 10) / 10}, {"watched", i.watched}};
        if (!i.with.isEmpty())
            o["with"] = QJsonArray::fromStringList(i.with);
        if (!i.picture.isEmpty()) {
            o["picture"] = i.picture;
            o["pictureScore"] = i.pictureScore;
            posters.insert(i.picture);
            if (backdrops.size() < kBackdrops)
                backdrops.insert(i.picture);
        }
        list << o;
    }
    QSaveFile f(folder + "/library.json");
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(QJsonObject{{"version", 2}, {"items", list}}).toJson(QJsonDocument::Compact));
    if (!f.commit())
        return false;
    // Pictures nobody shows any more. Young ones stay: a removed film can come back with undo,
    // and one that was just captured is not in any list yet.
    const QDateTime old = QDateTime::currentDateTime().addSecs(-600);
    const auto prune = [&](const QString& dir, const QSet<QString>& keep) {
        for (const QFileInfo& file : QDir(dir).entryInfoList({"*.jpg"}, QDir::Files))
            if (!keep.contains(file.fileName()) && file.lastModified() < old)
                QFile::remove(file.filePath());
    };
    prune(folder + "/posters", posters);
    prune(folder + "/backdrops", backdrops);
    return true;
}

// --- Pictures ----------------------------------------------------------------------------------------

QString LibraryStore::posterPath(const LibraryItem& i) const { return i.picture.isEmpty() ? QString() : m_folder + "/posters/" + i.picture; }
QString LibraryStore::backdropPath(const LibraryItem& i) const { return i.picture.isEmpty() ? QString() : m_folder + "/backdrops/" + i.picture; }

double LibraryStore::score(const QImage& frame) {
    if (frame.isNull())
        return 0;
    const QImage small = frame.scaled(64, 36, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    double sum = 0, squares = 0;
    int dark = 0;
    for (int y = 0; y < small.height(); ++y) {
        const uchar* line = small.constScanLine(y);
        for (int x = 0; x < small.width(); ++x) {
            const double v = line[x];
            sum += v;
            squares += v * v;
            dark += v < 24;
        }
    }
    const double n = small.width() * small.height(), mean = sum / n, spread = std::sqrt(std::max(0.0, squares / n - mean * mean));
    if (mean < 10 || mean > 245)
        return 0;
    // Contrast matters most; night scenes and fades lose, half-black pictures lose a little.
    return std::clamp(spread / 55, 0.0, 1.0) * std::clamp(mean / 60, 0.0, 1.0) * (1 - .6 * dark / n);
}

QString LibraryStore::savePicture(const QString& folder, const QString& key, const QImage& frame) {
    if (frame.isNull())
        return {};
    static std::atomic<int> count{0};
    // A new name each time, or image caches would keep showing the old picture.
    const QString name = QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(16)) +
                         '-' + QString::number(QDateTime::currentSecsSinceEpoch(), 36) + QString::number(count++ % 36, 36) + ".jpg";
    const auto save = [&](const QString& dir, int width, int quality) {
        QDir().mkpath(folder + dir);
        const QImage scaled = frame.width() > width ? frame.scaledToWidth(width, Qt::SmoothTransformation) : frame;
        QSaveFile f(folder + dir + '/' + name);
        return f.open(QIODevice::WriteOnly) && scaled.convertToFormat(QImage::Format_RGB888).save(&f, "JPG", quality) && f.commit();
    };
    return save("/posters", 640, 84) && save("/backdrops", 1920, 82) ? name : QString();
}
