#pragma once

#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// What was watched, without a model or a player: rules, texts and the file format.
// library.json and the folders posters/ and backdrops/ live in the data folder.
struct LibraryItem {
    QString path;         // as opened; URLs without user:password
    QString title;
    double position = 0;
    double duration = 0;  // 0 = unknown (live)
    qint64 watched = 0;   // ms since 1970
    QStringList with;     // who was in the room the last time
    QString picture;      // file name in posters/ and backdrops/
    double pictureScore = 0;
    bool stream = false;
    bool missing = false; // not stored

    QString key() const;
    double progress() const;  // 0..1
    bool finished() const;
    bool worthShowing() const; // started, not finished
    QString leftText() const;  // "47 minutes left"
    QString withText() const;  // "Sara and Nima"
    double resumeAt() const;   // -1 = from the beginning
};

class LibraryStore {
public:
    static constexpr int kMaxItems = 60, kBackdrops = 3;

    explicit LibraryStore(QString folder) : m_folder(std::move(folder)) {}

    bool load(); // false when there is no list yet
    void importV1(const QJsonArray& recentMedia);

    // Newest first.
    const QList<LibraryItem>& items() const { return m_items; }
    LibraryItem* find(const QString& path);
    // The entry for `path`, now the newest one. Null when it cannot be opened again later (a
    // friend's file, a pipe), so it is not kept at all.
    LibraryItem* opened(const QString& path, const QString& title, qint64 now);
    void remove(const QString& key);
    bool undoRemove(); // the last remove() or clear()
    void clear();

    // Everything needed to write, so the writing can happen on a worker thread. What another
    // SyncPlay window wrote meanwhile survives: of a film in both lists, the later viewing counts.
    struct Snapshot {
        QString folder;
        QList<LibraryItem> items;
        QHash<QString, qint64> removed; // key: when
        bool write() const;
    };
    Snapshot snapshot() const { return {m_folder, m_items, m_removed}; }

    QString posterPath(const LibraryItem& item) const;
    QString backdropPath(const LibraryItem& item) const;

    static bool canReopen(const QString& path);
    static QString keyOf(const QString& path);
    static QString titleOf(const QString& path); // readable name from the path alone
    // 0 = black, white or flat; 1 = a rich picture.
    static double score(const QImage& frame);
    // Saves both sizes under a new name and returns it, "" on failure. Slow: worker thread.
    static QString savePicture(const QString& folder, const QString& key, const QImage& frame);

private:
    static QList<LibraryItem> read(const QString& folder, bool* found = nullptr);
    QString m_folder;
    QList<LibraryItem> m_items, m_undo;
    QHash<QString, qint64> m_removed;
};
