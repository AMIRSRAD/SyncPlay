// STUB with a demo conversation. Replaced by the owner of this file.
#include "calls.h"
#include "ChatModel.h"

#include <QSize>
#include <QTime>

struct ChatModel::Private { QList<QVariantMap> rows; };
static QVariantMap line(const char* id, const char* who, const char* color, const QString& text, double film, bool first = true) {
    return {{"msgId", id}, {"kind", "text"}, {"sender", who}, {"color", QColor(color)}, {"isSelf", QByteArray(who) == "Alex"},
            {"firstOfGroup", first}, {"text", text}, {"richText", text.toHtmlEscaped()}, {"time", "21:04"}, {"filmTime", film},
            {"rightToLeft", text.isRightToLeft()}, {"reactions", QVariantList()}};
}
ChatModel::ChatModel(QObject* parent) : QAbstractListModel(parent), d(new Private) {
    if (qEnvironmentVariableIntValue("SYNCPLAY_DEMO") % 4 == 0) return;
    d->rows << QVariantMap{{"msgId", "d"}, {"kind", "day"}, {"text", "Today"}, {"richText", "Today"}};
    d->rows << QVariantMap{{"msgId", "s1"}, {"kind", "system"}, {"text", "Sara and Nima joined"}, {"richText", "Sara and Nima joined"}};
    auto a = line("1", "Sara", "#ffb4a2", "ok the boat is definitely coming back", 3560);
    a["reactions"] = QVariantList{QVariantMap{{"emoji", QStringLiteral("❤️")}, {"count", 2}, {"mine", true}, {"names", "You, Nima"}}};
    d->rows << a << line("2", "Nima", "#b6e3a1", QStringLiteral("نه بابا، اون یه قایق دیگه‌ست"), 3581);
    d->rows << line("3", "Alex", "#6fe0ea", "watch the light, it blinks twice", 3598);
    auto b = line("4", "Sara", "#ffb4a2", "wait. go back to 58:12", 3605);
    b["richText"] = "wait. go back to <a href=\"t:3492\">58:12</a>";
    b["replySender"] = "You"; b["replyText"] = "watch the light, it blinks twice"; b["replyId"] = "3";
    d->rows << b << line("5", "Sara", "#ffb4a2", "told you", 3609, false);
    auto big = line("6", "Nima", "#b6e3a1", QStringLiteral("😭🔥"), 3611); big["bigEmoji"] = true; d->rows << big;
    auto f = line("7", "Nima", "#b6e3a1", "", 3615, false); f["kind"] = "file"; f["fileName"] = "The Last Lighthouse.srt"; f["fileSize"] = 84213; f["fileState"] = "offered"; f["progress"] = 0.0; d->rows << f;
}
ChatModel::~ChatModel() = default;
int ChatModel::rowCount(const QModelIndex&) const { return int(d->rows.size()); }
QVariant ChatModel::data(const QModelIndex& i, int role) const {
    return i.row() >= 0 && i.row() < d->rows.size() ? d->rows[i.row()].value(roleNames().value(role)) : QVariant();
}
QHash<int, QByteArray> ChatModel::roleNames() const {
    return {{MsgIdRole, "msgId"}, {KindRole, "kind"}, {SenderRole, "sender"}, {IsSelfRole, "isSelf"}, {ColorRole, "color"},
            {FirstOfGroupRole, "firstOfGroup"}, {TextRole, "text"}, {RichTextRole, "richText"}, {RightToLeftRole, "rightToLeft"},
            {BigEmojiRole, "bigEmoji"}, {TimeRole, "time"}, {FilmTimeRole, "filmTime"}, {ReplySenderRole, "replySender"},
            {ReplyTextRole, "replyText"}, {ReplyIdRole, "replyId"}, {ReactionsRole, "reactions"}, {FileNameRole, "fileName"},
            {FileSizeRole, "fileSize"}, {ProgressRole, "progress"}, {FileStateRole, "fileState"}, {FileUrlRole, "fileUrl"},
            {ImageSizeRole, "imageSize"}};
}
int ChatModel::unread() const { return 0; }
QStringList ChatModel::typing() const { return qEnvironmentVariableIntValue("SYNCPLAY_DEMO") < 3 && qEnvironmentVariableIntValue("SYNCPLAY_DEMO") ? QStringList{"Nima"} : QStringList(); }
int ChatModel::seenBy() const { return 2; }
void ChatModel::send(const QString& text, const QString& reply) { called(__func__);
    if (text.trimmed().isEmpty()) return;
    beginInsertRows({}, rowCount(), rowCount());
    auto m = line(qPrintable(QString::number(rowCount() + 100)), "Alex", "#6fe0ea", text.trimmed(), 3612);
    m["time"] = QTime::currentTime().toString("HH:mm");
    if (int r = indexOf(reply); r >= 0) { m["replySender"] = d->rows[r]["sender"]; m["replyText"] = d->rows[r]["text"]; m["replyId"] = reply; }
    d->rows << m; endInsertRows(); emit countChanged(); emit messageAdded(rowCount() - 1);
}
void ChatModel::toggleReaction(const QString& id, const QString& emoji) {
    int r = indexOf(id); if (r < 0) return;
    QVariantList list = d->rows[r]["reactions"].toList(); bool found = false;
    for (int i = 0; i < list.size(); ++i) { auto m = list[i].toMap(); if (m["emoji"].toString() != emoji) continue;
        found = true; bool mine = m["mine"].toBool(); int c = m["count"].toInt() + (mine ? -1 : 1); m["mine"] = !mine; m["count"] = c;
        if (c) list[i] = m; else list.removeAt(i); break; }
    if (!found) list << QVariantMap{{"emoji", emoji}, {"count", 1}, {"mine", true}, {"names", "You"}};
    d->rows[r]["reactions"] = list; emit dataChanged(index(r), index(r));
}
void ChatModel::userTyping() { called(__func__); }
void ChatModel::sendFile(const QString&) { called(__func__); }
void ChatModel::sendMoment() { called(__func__); }
void ChatModel::acceptFile(const QString& id) { called(__func__); int r = indexOf(id); if (r >= 0) { d->rows[r]["fileState"] = "moving"; d->rows[r]["progress"] = 0.4; emit dataChanged(index(r), index(r)); } }
void ChatModel::declineFile(const QString& id) { called(__func__); int r = indexOf(id); if (r >= 0) { d->rows[r]["fileState"] = "declined"; emit dataChanged(index(r), index(r)); } }
void ChatModel::retryFile(const QString&) { called(__func__); }
void ChatModel::openFile(const QString&) { called(__func__); }
void ChatModel::showFile(const QString&) { called(__func__); }
void ChatModel::markRead() { called(__func__); }
int ChatModel::indexOf(const QString& id) const { for (int i = 0; i < d->rows.size(); ++i) if (d->rows[i]["msgId"] == id) return i; return -1; }
void ChatModel::clearHistory() { called(__func__); }
QVariantMap ChatModel::at(int row) const { return row >= 0 && row < d->rows.size() ? d->rows[row] : QVariantMap(); }
