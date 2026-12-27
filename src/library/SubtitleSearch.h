#pragma once

#include <QObject>
#include <QVariantList>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <memory>

// OpenSubtitles.com search and download for the current film.
class SubtitleSearch : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString state READ state NOTIFY changed) // "idle" | "searching" | "results" | "downloading" | "error"
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QVariantList results READ results NOTIFY changed) // [{id, language, name, downloads, exact}]

public:
    static SubtitleSearch* instance();
    static SubtitleSearch* create(QQmlEngine*, QJSEngine*);
    ~SubtitleSearch() override;
    QString state() const; QString message() const; QVariantList results() const;
    Q_INVOKABLE void search(const QString& words = QString()); // empty: by file fingerprint + name
    Q_INVOKABLE void download(const QString& id);              // loads it when done
    Q_INVOKABLE void reset(); // forgets the search; a download goes on

signals:
    void changed();

private:
    explicit SubtitleSearch(QObject* parent = nullptr);
    void set(const QString& state, const QString& message);
    QString found() const;
    struct Private;
    std::unique_ptr<Private> d;
};
