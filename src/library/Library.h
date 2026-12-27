#pragma once

#include <QAbstractListModel>
#include <QUrl>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <memory>

// "Keep watching": films and streams opened before, newest first.
class Library : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    // The newest entry as a map with the role names below, or empty. For the big picture on Home:
    // the newest one whose file is still there. It also has `backdrop`, a picture about 1920 px wide (file URL, or "" until there is one).
    Q_PROPERTY(QVariantMap latest READ latest NOTIFY countChanged)

public:
    enum Role { PathRole = Qt::UserRole + 1, TitleRole, PositionRole, DurationRole, ProgressRole,
                LeftTextRole, PosterRole, IsStreamRole, MissingRole, WithRole };
    // QML: path title position duration progress(0..1) leftText("47 minutes left") poster(url or "")
    // isStream missing(file moved or deleted) watchedWith("Sara and Nima" or "")

    static Library* instance();
    static Library* create(QQmlEngine*, QJSEngine*);
    ~Library() override;
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariantMap latest() const;

    Q_INVOKABLE void remove(int row);
    Q_INVOKABLE void undoRemove();
    Q_INVOKABLE void clear();
    double resumePosition(const QString& path) const; // -1 = start from the beginning
    QString posterFile(const QString& path) const;    // "" = none
    void flush(); // when the app closes: the position of the open film goes to disk now

signals:
    void countChanged();

private:
    explicit Library(QObject* parent = nullptr);
    struct Private;
    std::unique_ptr<Private> d;
};
