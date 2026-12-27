#include "FilmDelays.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QSaveFile>

#include <cmath>

#include "Settings.h"

static constexpr int kMost = 300;
static QString fileName() { return Settings::dataDir() + QStringLiteral("/film-delays.json"); }
static double changed(const QJsonValue& film) { return film.toArray().at(2).toDouble(); }

static void dropOldest(QJsonObject& films) {
    while (films.size() > kMost) {
        auto oldest = films.begin();
        for (auto i = films.begin(); i != films.end(); ++i)
            if (changed(i.value()) < changed(oldest.value())) oldest = i;
        films.erase(oldest);
    }
}

// False when the file is there but another program holds it just now.
static bool read(const QString& name, QJsonObject& films) {
    QFile f(name);
    if (!f.exists()) return true;
    if (!f.open(QIODevice::ReadOnly)) return false;
    if (f.size() < 1 << 20) films = QJsonDocument::fromJson(f.readAll()).object();
    return true;
}

QString FilmDelays::key(const QString& path) {
    const bool link = path.contains(QLatin1String("://"));
    const QByteArray h = QCryptographicHash::hash((link ? path : path.toLower()).toUtf8(), QCryptographicHash::Sha256);
    return QString::fromLatin1(h.first(12).toHex());
}

void FilmDelays::load() {
    if (!std::exchange(m_loaded, true)) read(fileName(), m_films);
}

FilmDelays::Pair FilmDelays::of(const QString& path) {
    load();
    const QJsonArray a = m_films.value(key(path)).toArray();
    const auto sane = [](double v, double most) { return std::isfinite(v) ? std::clamp(v, -most, most) : 0.0; };
    return {sane(a.at(0).toDouble(), 10), sane(a.at(1).toDouble(), 120)};
}

void FilmDelays::remember(const QString& path, Pair d) {
    load();
    const QString k = key(path);
    if (d.audio == 0 && d.subtitles == 0 && !m_films.contains(k)) return;
    m_films[k] = QJsonArray{d.audio, d.subtitles, QDateTime::currentMSecsSinceEpoch() / 1000.0};
    dropOldest(m_films);
    m_dirty = true;
}

std::function<bool()> FilmDelays::writer() {
    m_dirty = false;
    *m_failed = false;
    return [films = m_films, name = fileName(), failed = m_failed]() mutable {
        static QMutex lock;
        QMutexLocker l(&lock);
        QJsonObject there;
        bool ok = read(name, there);
        if (ok) {
            for (auto i = there.constBegin(); i != there.constEnd(); ++i)
                if (!films.contains(i.key()) || changed(i.value()) > changed(films.value(i.key()))) films[i.key()] = i.value();
            dropOldest(films);
            QSaveFile f(name);
            ok = f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(films).toJson(QJsonDocument::Compact)) > 0 && f.commit();
        }
        if (!ok) *failed = true; // still dirty: tried again with the next change, or at the end
        return ok;
    };
}
