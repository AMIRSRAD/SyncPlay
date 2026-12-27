#include "Fakes.h"

#include <QSignalSpy>
#include <cmath>

#include "PeerModel.h"

static Peer person(int id, const QString& name, const QString& note = {}) {
    Peer p;
    p.id = id;
    p.name = name;
    p.note = note;
    p.color = PeerModel::colorFor(name);
    return p;
}
static double light(const QColor& c) {
    const auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}
static double contrast(const QColor& a, const QColor& b) {
    const double x = light(a) + 0.05, y = light(b) + 0.05;
    return x > y ? x / y : y / x;
}

// Rows may only appear, leave, move or change where something really happened, or the list flickers.
CASE(people_rows) {
    PeerModel m;
    QSignalSpy in(&m, &PeerModel::rowsInserted), out(&m, &PeerModel::rowsRemoved), moved(&m, &PeerModel::rowsMoved),
            reset(&m, &PeerModel::modelReset), changed(&m, &PeerModel::dataChanged);
    m.setPeers({person(1, "Me"), person(2, "Sara"), person(3, "Nima")});
    SAME(m.rowCount(), 3);
    in.clear();
    m.setPeers({person(1, "Me"), person(2, "Sara"), person(3, "Nima")});
    SAME(in.size() + out.size() + moved.size() + changed.size(), qsizetype(0));
    m.setPeers({person(1, "Me"), person(2, "Sara", "Loading"), person(3, "Nima")});
    SAME(changed.size(), qsizetype(1));
    SAME(changed[0][0].toModelIndex().row(), 1);
    SAME(changed[0][2].value<QList<int>>(), QList<int>{PeerModel::NoteRole});
    m.setPeers({person(1, "Me"), person(3, "Nima"), person(4, "Leo")});
    SAME(out.size(), qsizetype(1));
    SAME(out[0][1].toInt(), 1);
    SAME(in.size(), qsizetype(1));
    SAME(reset.size(), qsizetype(0));
    SAME(m.data(m.index(2), PeerModel::NameRole).toString(), QStringLiteral("Leo"));
    m.setPeers({person(4, "Leo"), person(3, "Nima"), person(1, "Me")});
    SAME(m.data(m.index(0), PeerModel::NameRole).toString(), QStringLiteral("Leo"));
    SAME(m.data(m.index(2), PeerModel::NameRole).toString(), QStringLiteral("Me"));
    m.setPeers({});
    SAME(m.rowCount(), 0);
}

CASE(people_colours) {
    const QStringList names{"Sara", "Nima", "Leo", "Kim", "Amir", "Guest", "Mina", "Ali", "Zoe", "Max"};
    const QColor before = PeerModel::colorFor("Sara");
    QSet<QRgb> used;
    for (const auto& n : names) {
        PeerModel::giveColor(n);
        const QColor c = PeerModel::colorFor(n);
        used.insert(c.rgb());
        // As a filled circle with white or dark letters, and as a name on either background.
        CHECK(contrast(c, QColor("#12161c")) >= 3.0 && contrast(c, Qt::white) >= 3.0);
    }
    SAME(used.size(), names.size()); // no two people in one room look the same
    SAME(PeerModel::colorFor("Sara").rgb(), before.rgb());
    PeerModel::forgetColors();
    SAME(PeerModel::colorFor("Sara").rgb(), before.rgb());
}
