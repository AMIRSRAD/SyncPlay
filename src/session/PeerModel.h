#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QtQml/qqmlregistration.h>

struct Peer {
    int id = 0;
    QString name;            // never empty: "Guest" when unknown
    bool isSelf = false;
    bool isHost = false;
    bool ready = false;
    bool buffering = false;
    bool speaking = false;
    bool inCall = false;
    bool micMuted = false;
    bool away = false;       // connection lost, may come back
    QString note;            // "Ready", "Opening the film", "12 s behind", "Different file"
    int pingMs = -1;
    QColor color;            // avatar colour, stable per name
};

class PeerModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Session.peers")
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Role { IdRole = Qt::UserRole + 1, NameRole, InitialRole, IsSelfRole, IsHostRole, ReadyRole,
                BufferingRole, SpeakingRole, InCallRole, MicMutedRole, AwayRole, NoteRole, PingRole, ColorRole };
    // QML role names: peerId name initial isSelf isHost ready buffering speaking inCall
    // micMuted away note ping color

    explicit PeerModel(QObject* parent = nullptr);
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setPeers(const QList<Peer>& peers); // minimal row changes, so the UI animates properly
    const QList<Peer>& peers() const { return m_peers; }
    static QColor colorFor(const QString& name);
    // Reserves a colour for somebody in this room. True when it is not the name's usual one.
    static bool giveColor(const QString& name);
    static void forgetColors(); // a new room starts

signals:
    void countChanged();

private:
    QList<Peer> m_peers;
};
