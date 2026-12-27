// STUB with demo films. Replaced by the owner of this file.
#include "calls.h"
#include "Library.h"

struct Library::Private { QList<QVariantMap> rows; };
Library::Library(QObject* parent) : QAbstractListModel(parent), d(new Private) {
    if (!qEnvironmentVariableIntValue("SYNCPLAY_DEMO")) return;
    auto add = [&](const char* t, const char* left, double p, const char* with, const char* art = "") {
        d->rows << QVariantMap{{"path", QString("demo:/%1").arg(t)}, {"title", t}, {"leftText", left}, {"progress", p},
                               {"poster", *art ? QUrl::fromLocalFile(QStringLiteral(SYNCPLAY_SOURCE_DIR "/tests/ui_demo/art/") + art + ".svg").toString() : QString()}, {"isStream", false}, {"missing", false}, {"watchedWith", with}}; };
    add("The Last Lighthouse", "47 minutes left", .56, "Sara and Nima"); add("Night Train North", "38 minutes left", .62, "", "train");
    add("Reef, episode 3", "12 minutes left", .74, "Sara", "reef"); add("The Long Field", "1 hour 20 minutes left", .24, "", "hills"); add("Small Hours", "51 minutes left", .48, "", "city");
}
Library::~Library() = default;
Library* Library::instance() { static auto* s = new Library; return s; }
Library* Library::create(QQmlEngine*, QJSEngine*) { QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership); return instance(); }
int Library::rowCount(const QModelIndex&) const { return int(d->rows.size()); }
QVariant Library::data(const QModelIndex& i, int role) const { return i.row() >= 0 && i.row() < d->rows.size() ? d->rows[i.row()].value(roleNames().value(role)) : QVariant(); }
QHash<int, QByteArray> Library::roleNames() const {
    return {{PathRole, "path"}, {TitleRole, "title"}, {PositionRole, "position"}, {DurationRole, "duration"}, {ProgressRole, "progress"},
            {LeftTextRole, "leftText"}, {PosterRole, "poster"}, {IsStreamRole, "isStream"}, {MissingRole, "missing"}, {WithRole, "watchedWith"}};
}
QVariantMap Library::latest() const { return d->rows.isEmpty() ? QVariantMap() : d->rows.first(); }
void Library::remove(int row) { called(__func__); if (row < 0 || row >= d->rows.size()) return; beginRemoveRows({}, row, row); d->rows.removeAt(row); endRemoveRows(); emit countChanged(); }
void Library::undoRemove() { called(__func__); }
void Library::clear() { called(__func__); }
double Library::resumePosition(const QString&) const { return -1; }
