// STUB with demo people. Replaced by the owner of this file.
#include "calls.h"
#include "PeerModel.h"

PeerModel::PeerModel(QObject* parent) : QAbstractListModel(parent) {
    if (qEnvironmentVariableIntValue("SYNCPLAY_DEMO")) {
        Peer a; a.id = 1; a.name = "Alex"; a.isSelf = true; a.isHost = true; a.ready = true; a.note = "Host"; a.color = "#6fe0ea";
        Peer b; b.id = 2; b.name = "Sara"; b.ready = true; b.note = "Ready"; b.speaking = true; b.inCall = true; b.pingMs = 38; b.color = "#ffb4a2";
        Peer c; c.id = 3; c.name = "Nima"; if (qEnvironmentVariableIntValue("SYNCPLAY_DEMO") < 3) { c.note = "Opening the film"; c.buffering = true; } c.pingMs = 64; c.color = "#b6e3a1";
        m_peers = {a, b, c};
    }
}
int PeerModel::rowCount(const QModelIndex&) const { return int(m_peers.size()); }
QVariant PeerModel::data(const QModelIndex& i, int role) const {
    if (i.row() < 0 || i.row() >= m_peers.size()) return {};
    const Peer& p = m_peers[i.row()];
    switch (role) {
    case IdRole: return p.id; case NameRole: return p.name; case InitialRole: return p.name.left(1).toUpper();
    case IsSelfRole: return p.isSelf; case IsHostRole: return p.isHost; case ReadyRole: return p.ready;
    case BufferingRole: return p.buffering; case SpeakingRole: return p.speaking; case InCallRole: return p.inCall;
    case MicMutedRole: return p.micMuted; case AwayRole: return p.away; case NoteRole: return p.note;
    case PingRole: return p.pingMs; case ColorRole: return p.color;
    }
    return {};
}
QHash<int, QByteArray> PeerModel::roleNames() const {
    return {{IdRole, "peerId"}, {NameRole, "name"}, {InitialRole, "initial"}, {IsSelfRole, "isSelf"}, {IsHostRole, "isHost"},
            {ReadyRole, "ready"}, {BufferingRole, "buffering"}, {SpeakingRole, "speaking"}, {InCallRole, "inCall"},
            {MicMutedRole, "micMuted"}, {AwayRole, "away"}, {NoteRole, "note"}, {PingRole, "ping"}, {ColorRole, "color"}};
}
void PeerModel::setPeers(const QList<Peer>& peers) { beginResetModel(); m_peers = peers; endResetModel(); emit countChanged(); }
QColor PeerModel::colorFor(const QString& name) { return QColor::fromHsl(int(qHash(name) % 360), 190, 200); }
