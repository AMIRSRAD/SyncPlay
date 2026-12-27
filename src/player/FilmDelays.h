#pragma once

#include <QJsonObject>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

// Sound and subtitle delays belong to one film: this keeps them between sessions, for the last
// few hundred films that needed any. Films are stored as a fingerprint, not by name or link.
class FilmDelays {
public:
    struct Pair { double audio = 0, subtitles = 0; };
    Pair of(const QString& path);
    void remember(const QString& path, Pair delays);
    bool dirty() const { return m_dirty || *m_failed; }
    // What to run, on any thread, to save the present state. Another SyncPlay window may have
    // written meanwhile: for each film the later change counts.
    std::function<bool()> writer();

private:
    static QString key(const QString& path);
    void load();
    // fingerprint: [audio, subtitles, when changed]. Delays set back to 0 stay in the list, or
    // the old ones would come back from the file.
    QJsonObject m_films;
    bool m_loaded = false, m_dirty = false;
    std::shared_ptr<std::atomic<bool>> m_failed = std::make_shared<std::atomic<bool>>(false);
};
