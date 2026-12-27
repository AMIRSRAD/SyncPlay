#include "PeerModel.h"

#include <QHash>
#include <QSet>
#include <cmath>

#include "ChatText.h"

namespace {

// Twelve hues that are easy to tell apart, all with the same brightness: about 4:1 against
// white and against the dark theme alike.
constexpr int kHues[] = {205, 14, 145, 285, 38, 175, 330, 235, 85, 260, 0, 310};
constexpr int kColors = int(std::size(kHues));

double luminance(const QColor& c) {
    const auto part = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * part(c.redF()) + 0.7152 * part(c.greenF()) + 0.0722 * part(c.blueF());
}

const QColor& color(int index) {
    static const QList<QColor> all = [] {
        QList<QColor> list;
        for (const int hue : kHues) {
            double low = 0.05, high = 0.95;
            for (int i = 0; i < 20; ++i) {
                const double mid = (low + high) / 2;
                (luminance(QColor::fromHslF(float(hue) / 360.f, 0.62f, float(mid))) < 0.205 ? low : high) = mid;
            }
            list.append(QColor::fromHslF(float(hue) / 360.f, 0.62f, float(low)).toRgb());
        }
        return list;
    }();
    return all[index % kColors];
}

QString keyOf(const QString& name) { return name.normalized(QString::NormalizationForm_KC).simplified().toCaseFolded(); }

// FNV-1a, so a name has the same colour on every PC and in every version.
int baseColor(const QString& key) {
    quint32 h = 2166136261u;
    for (const char c : key.toUtf8())
        h = (h ^ quint8(c)) * 16777619u;
    return int((h ^ (h >> 15)) % kColors);
}

// Colours given out in the current room, so two people here never look the same while colours last.
QHash<QString, int>& taken() {
    static QHash<QString, int> t;
    return t;
}

QString initialOf(const QString& name) {
    for (const uint c : name.toUcs4())
        if (QChar::isLetterOrNumber(c))
            return QString::fromUcs4(reinterpret_cast<const char32_t*>(&c), 1).toUpper();
    return QStringLiteral("?");
}

QVariant value(const Peer& p, int role) {
    switch (role) {
    case PeerModel::IdRole: return p.id;
    case PeerModel::NameRole: return p.name;
    case PeerModel::InitialRole: return initialOf(p.name);
    case PeerModel::IsSelfRole: return p.isSelf;
    case PeerModel::IsHostRole: return p.isHost;
    case PeerModel::ReadyRole: return p.ready;
    case PeerModel::BufferingRole: return p.buffering;
    case PeerModel::SpeakingRole: return p.speaking;
    case PeerModel::InCallRole: return p.inCall;
    case PeerModel::MicMutedRole: return p.micMuted;
    case PeerModel::AwayRole: return p.away;
    case PeerModel::NoteRole: return p.note;
    case PeerModel::PingRole: return p.pingMs;
    case PeerModel::ColorRole: return p.color;
    }
    return {};
}

QList<int> differences(const Peer& a, const Peer& b) {
    QList<int> roles;
    if (a.name != b.name) roles << PeerModel::NameRole << PeerModel::InitialRole;
    if (a.isSelf != b.isSelf) roles << PeerModel::IsSelfRole;
    if (a.isHost != b.isHost) roles << PeerModel::IsHostRole;
    if (a.ready != b.ready) roles << PeerModel::ReadyRole;
    if (a.buffering != b.buffering) roles << PeerModel::BufferingRole;
    if (a.speaking != b.speaking) roles << PeerModel::SpeakingRole;
    if (a.inCall != b.inCall) roles << PeerModel::InCallRole;
    if (a.micMuted != b.micMuted) roles << PeerModel::MicMutedRole;
    if (a.away != b.away) roles << PeerModel::AwayRole;
    if (a.note != b.note) roles << PeerModel::NoteRole;
    if (a.pingMs != b.pingMs) roles << PeerModel::PingRole;
    if (a.color != b.color) roles << PeerModel::ColorRole;
    return roles;
}

} // namespace

PeerModel::PeerModel(QObject* parent) : QAbstractListModel(parent) {}

int PeerModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(m_peers.size()); }

QVariant PeerModel::data(const QModelIndex& i, int role) const {
    return i.row() < 0 || i.row() >= m_peers.size() ? QVariant() : value(m_peers[i.row()], role);
}

QHash<int, QByteArray> PeerModel::roleNames() const {
    return {{IdRole, "peerId"}, {NameRole, "name"}, {InitialRole, "initial"}, {IsSelfRole, "isSelf"}, {IsHostRole, "isHost"},
            {ReadyRole, "ready"}, {BufferingRole, "buffering"}, {SpeakingRole, "speaking"}, {InCallRole, "inCall"},
            {MicMutedRole, "micMuted"}, {AwayRole, "away"}, {NoteRole, "note"}, {PingRole, "ping"}, {ColorRole, "color"}};
}

void PeerModel::setPeers(const QList<Peer>& wanted) {
    const qsizetype before = m_peers.size();
    QSet<int> ids;
    for (const Peer& p : wanted)
        ids.insert(p.id);
    for (int i = int(m_peers.size()) - 1; i >= 0; --i) {
        if (ids.contains(m_peers[i].id))
            continue;
        beginRemoveRows({}, i, i);
        m_peers.removeAt(i);
        endRemoveRows();
    }
    for (int i = 0; i < wanted.size(); ++i) {
        int at = i;
        while (at < m_peers.size() && m_peers[at].id != wanted[i].id)
            ++at;
        if (at == m_peers.size()) {
            beginInsertRows({}, i, i);
            m_peers.insert(i, wanted[i]);
            endInsertRows();
            continue;
        }
        if (at != i) {
            beginMoveRows({}, at, at, {}, i);
            m_peers.move(at, i);
            endMoveRows();
        }
        const QList<int> roles = differences(m_peers[i], wanted[i]);
        if (!roles.isEmpty()) {
            m_peers[i] = wanted[i];
            emit dataChanged(index(i), index(i), roles);
        }
    }
    if (m_peers.size() != before)
        emit countChanged();
}

QColor PeerModel::colorFor(const QString& name) {
    const QString key = keyOf(name);
    return color(taken().value(key, baseColor(key)));
}

bool PeerModel::giveColor(const QString& name) {
    auto& t = taken();
    const QString key = keyOf(name);
    if (t.contains(key))
        return false;
    const int base = baseColor(key);
    int pick = base;
    const auto used = t.values();
    for (int i = 0; i < kColors; ++i)
        if (!used.contains((base + i) % kColors)) {
            pick = (base + i) % kColors;
            break;
        }
    t.insert(key, pick);
    return pick != base;
}

void PeerModel::forgetColors() { taken().clear(); }
