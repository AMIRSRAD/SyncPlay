#include "ChatModel.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QMap>
#include <QRandomGenerator>
#include <QSet>
#include <QSize>
#include <QTimer>
#include <QUrl>
#include <cmath>

#include "App.h"
#include "ChatHistory.h"
#include "ChatPictures.h"
#include "ChatText.h"
#include "Control.h"
#include "MpvPlayer.h"
#include "PeerModel.h"
#include "Settings.h"

namespace {
constexpr qint64 kGroupGap = 3 * 60 * 1000;
constexpr qint64 kPeopleGap = 2 * 60 * 1000; // "Sara and Nima joined" on one line
constexpr int kMaxRows = 12000, kTrimRows = 2000;
constexpr qsizetype kMaxBytes = 8000;        // of one message on the wire
constexpr int kNewLineStays = 10000;         // ms after reading, so that the eye finds it
constexpr int kMaxReactions = 24;            // kinds of emoji on one message
constexpr qint64 kMaxShare = 2LL * 1024 * 1024 * 1024;

QString newId() {
    return QStringLiteral("%1%2").arg(QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0'))
            .arg(QRandomGenerator::system()->generate(), 8, 16, QLatin1Char('0'));
}

bool isMessage(const ChatRow& r) { return r.kind != ChatRow::System && r.kind != ChatRow::Day; }

QString kindName(ChatRow::Kind k) {
    switch (k) {
    case ChatRow::Text: return QStringLiteral("text");
    case ChatRow::System: return QStringLiteral("system");
    case ChatRow::File: return QStringLiteral("file");
    case ChatRow::Image: return QStringLiteral("image");
    case ChatRow::Day: return QStringLiteral("day");
    }
    return {};
}

double saneFilmTime(double t) { return std::isfinite(t) && t >= 0 && t < 1e6 ? t : -1.0; }

// Apps without a nickname call themselves different things in different messages.
QString plainName(const QString& name) {
    static const QSet<QString> none{"", "guest", "user", "peer", "host"};
    const QString n = name.trimmed().toCaseFolded();
    return none.contains(n) ? QString() : n;
}
} // namespace

struct ChatModel::Private {
    ChatModel* q;
    ChatLink* link = nullptr;
    QList<ChatRow> rows;
    // Row = number - first. Only the ends of the list ever grow or shrink, so numbers stay valid.
    qint64 first = 0;
    QHash<QString, qint64> byId, byShare;
    std::unique_ptr<ChatHistory> history;
    QThreadPool worker; // pictures and looking at files to send
    QString folder;
    bool inRoom = false;
    int room = 0;       // counts rooms, so late answers of an old one are dropped
    int counter = 0;
    int unread = 0, seenBy = 0;
    qint64 newFrom = -1;         // number of the first unread row, also for a while after reading
    QTimer newTimer;
    qint64 myLast = -1;
    QHash<QString, qint64> seen; // pid -> newest message they have seen
    QString lastSeenSent;
    struct Typist { QString name; qint64 until; };
    QMap<QString, Typist> typists;
    QTimer typingTimer, seenTimer, quietTimer;
    QElapsedTimer typingSent;
    bool typingOn = false;
    QStringList outbox;          // ids of my messages written while offline
    // The latest line about people, while more names can still be added to it.
    struct { qint64 number = -1; bool joined = false; bool back = false; QStringList names; qint64 at = 0; } people;
    QHash<QString, qint64> progressAt;
    QSet<QString> forgotten;     // transfers whose line was cleared away

    explicit Private(ChatModel* model) : q(model) {
        worker.setMaxThreadCount(2);
        typingTimer.setInterval(1000);
        QObject::connect(&typingTimer, &QTimer::timeout, q, [this] { expireTypists(); });
        seenTimer.setSingleShot(true);
        seenTimer.setInterval(400);
        QObject::connect(&seenTimer, &QTimer::timeout, q, [this] { tellSeen(); });
        quietTimer.setSingleShot(true);
        quietTimer.setInterval(4000);
        QObject::connect(&quietTimer, &QTimer::timeout, q, [this] { stopTyping(); });
        newTimer.setSingleShot(true);
        newTimer.setInterval(kNewLineStays);
        QObject::connect(&newTimer, &QTimer::timeout, q, [this] { setNewFrom(-1); });
    }

    QString chatFolder() {
        if (folder.isEmpty())
            folder = Settings::dataDir() + QStringLiteral("/chat");
        return folder;
    }
    QString pictures() { return chatFolder() + QStringLiteral("/pictures"); }
    ChatHistory& store() {
        if (!history)
            history = std::make_unique<ChatHistory>(chatFolder());
        return *history;
    }

    int rowOf(qint64 number) const { return number < first || number - first >= rows.size() ? -1 : int(number - first); }
    int rowOfId(const QString& id) const { const auto i = byId.constFind(id); return i == byId.cend() ? -1 : rowOf(*i); }
    int rowOfShare(const QString& id) const { const auto i = byShare.constFind(id); return i == byShare.cend() ? -1 : rowOf(*i); }
    void changed(int row, const QList<int>& roles = {}) { emit q->dataChanged(q->index(row), q->index(row), roles); }

    static void prepare(ChatRow& r) {
        r.rtl = ChatText::rightToLeft(r.text);
        r.big = r.kind == ChatRow::Text && ChatText::bigEmoji(r.text);
        r.times = r.kind == ChatRow::Text && ChatText::hasTimes(r.text);
    }
    static bool startsGroup(const ChatRow* before, const ChatRow& r) {
        if (!before || !isMessage(*before) || !isMessage(r))
            return true;
        // A person keeps one pid per run of the app; 1.x and saved messages only have a name.
        const bool same = before->self == r.self &&
                          (r.self || (!before->pid.isEmpty() && !r.pid.isEmpty() ? before->pid == r.pid
                                                                                 : before->sender == r.sender));
        return !same || r.at - before->at > kGroupGap || r.at < before->at - 1000;
    }
    static QDate dayOf(const ChatRow& r) { return QDateTime::fromMSecsSinceEpoch(r.at).date(); }
    static ChatRow dayRow(const ChatRow& r) {
        ChatRow d;
        d.kind = ChatRow::Day;
        d.at = r.at;
        d.id = QStringLiteral("day-%1").arg(dayOf(r).toJulianDay());
        return d;
    }

    int append(ChatRow r) {
        prepare(r);
        const ChatRow* last = rows.isEmpty() ? nullptr : &rows.last();
        const bool newDay = !last || dayOf(*last) != dayOf(r);
        r.first = newDay || startsGroup(last, r);
        const int at = int(rows.size());
        q->beginInsertRows({}, at, at + (newDay ? 1 : 0));
        if (newDay)
            rows.append(dayRow(r));
        const qint64 number = first + rows.size();
        byId.insert(r.id, number);
        if (!r.share.isEmpty())
            byShare.insert(r.share, number);
        rows.append(std::move(r));
        q->endInsertRows();
        if (newDay && at > 0) // "Today" has become "Yesterday"
            for (int i = at - 1; i >= 0; --i)
                if (rows[i].kind == ChatRow::Day) {
                    changed(i, {TextRole, RichTextRole});
                    break;
                }
        trim();
        emit q->countChanged();
        return rowOf(number);
    }

    void trim() {
        if (rows.size() <= kMaxRows)
            return;
        q->beginRemoveRows({}, 0, kTrimRows - 1);
        for (int i = 0; i < kTrimRows; ++i) {
            byId.remove(rows[i].id);
            byShare.remove(rows[i].share);
        }
        rows.remove(0, kTrimRows);
        first += kTrimRows;
        q->endRemoveRows();
        if (newFrom >= 0)
            setNewFrom(qMax(newFrom, first));
    }

    void reset() {
        q->beginResetModel();
        rows.clear();
        byId.clear();
        byShare.clear();
        progressAt.clear();
        forgotten.clear();
        first = 0;
        q->endResetModel();
        people.number = -1;
        outbox.clear();
        seen.clear();
        myLast = -1;
        lastSeenSent.clear();
        typists.clear();
        typingTimer.stop();
        seenTimer.stop();
        quietTimer.stop();
        typingOn = false;
        unread = seenBy = 0;
        setNewFrom(-1);
        emit q->countChanged();
        emit q->unreadChanged();
        emit q->typingChanged();
        emit q->seenChanged();
    }

    void prepend(QList<ChatRow> old) {
        QList<ChatRow> add;
        add.reserve(old.size() + 16);
        for (auto& r : old) {
            if (byId.contains(r.id))
                continue;
            prepare(r);
            const ChatRow* before = add.isEmpty() ? nullptr : &add.last();
            if (!before || dayOf(*before) != dayOf(r)) {
                add.append(dayRow(r));
                r.first = true;
            } else {
                r.first = startsGroup(before, r);
            }
            add.append(std::move(r));
        }
        if (add.isEmpty())
            return;
        // The day divider of today's first line moves up with the older lines of today.
        if (!rows.isEmpty() && rows.first().kind == ChatRow::Day && dayOf(rows.first()) == dayOf(add.last())) {
            q->beginRemoveRows({}, 0, 0);
            byId.remove(rows.first().id);
            rows.removeFirst();
            ++first;
            q->endRemoveRows();
        }
        const int n = int(add.size());
        q->beginInsertRows({}, 0, n - 1);
        first -= n;
        for (int i = 0; i < n; ++i)
            byId.insert(add[i].id, first + i);
        add.append(std::move(rows));
        rows = std::move(add);
        q->endInsertRows();
        setNewFrom(newFrom); // the same message, further down
        if (n < rows.size()) {
            const bool starts = startsGroup(&rows[n - 1], rows[n]);
            if (rows[n].first != starts) {
                rows[n].first = starts;
                changed(n, {FirstOfGroupRole});
            }
        }
        emit q->countChanged();
    }

    // --- what the roles say

    QString dayText(const ChatRow& r) const {
        const QDate d = dayOf(r), today = QDate::currentDate();
        if (d == today) return ChatModel::tr("Today");
        if (d == today.addDays(-1)) return ChatModel::tr("Yesterday");
        const QLocale l;
        if (d.daysTo(today) < 7 && d < today) return l.toString(d, QStringLiteral("dddd"));
        return l.toString(d, d.year() == today.year() ? QStringLiteral("d MMMM") : QStringLiteral("d MMMM yyyy"));
    }
    QString richOf(const ChatRow& r) const {
        if (r.kind == ChatRow::Day) return dayText(r).toHtmlEscaped();
        if (r.kind == ChatRow::System) return r.text.toHtmlEscaped(); // a name is never a link
        if (!r.richReady) {
            r.rich = ChatText::rich(r.text, r.times && link ? link->filmLength() : 0.0);
            r.richReady = true;
        }
        return r.rich;
    }
    QVariantList reactionsOf(const ChatRow& r) const {
        QVariantList out;
        for (const auto& x : r.reactions) {
            QStringList names = x.who;
            if (x.mine) names.prepend(ChatModel::tr("You"));
            const int count = int(names.size());
            if (count > 12) {
                names = names.first(12);
                names.append(ChatModel::tr("%1 more").arg(count - 12));
            }
            out.append(QVariantMap{{"emoji", x.emoji}, {"count", count}, {"mine", x.mine}, {"names", names.join(QStringLiteral(", "))}});
        }
        return out;
    }
    QString urlOf(const ChatRow& r) const {
        const bool shown = !r.path.isEmpty() && (r.state == u"done" || r.outgoing);
        return shown ? QUrl::fromLocalFile(r.path).toString(QUrl::FullyEncoded) : QString();
    }
    QVariant value(const ChatRow& r, int role) const {
        switch (role) {
        case MsgIdRole: return r.id;
        case KindRole: return kindName(r.kind);
        case SenderRole: return r.sender;
        case IsSelfRole: return r.self;
        case ColorRole: return isMessage(r) ? PeerModel::colorFor(r.sender) : QColor();
        case FirstOfGroupRole: return r.first;
        case TextRole: return r.kind == ChatRow::Day ? dayText(r) : r.text;
        case RichTextRole: return richOf(r);
        case RightToLeftRole: return r.rtl;
        case BigEmojiRole: return r.big;
        case TimeRole: return isMessage(r) ? QDateTime::fromMSecsSinceEpoch(r.at).toString(QStringLiteral("HH:mm")) : QString();
        case FilmTimeRole: return r.film;
        case ReplySenderRole: {
            if (r.replyId.isEmpty() && r.replyText.isEmpty()) return QString();
            const int o = rowOfId(r.replyId);
            return o >= 0 && rows[o].self ? ChatModel::tr("You") : r.replySender;
        }
        case ReplyTextRole: return r.replyText;
        case ReplyIdRole: return r.replyId;
        case ReactionsRole: return reactionsOf(r);
        case FileNameRole: return r.fileName;
        case FileSizeRole: return r.size;
        case ProgressRole: return r.progress;
        case FileStateRole: return r.state;
        case FileUrlRole: return urlOf(r);
        case ImageSizeRole: return r.imageSize;
        }
        return {};
    }

    // --- people

    static QString nameList(const QStringList& n) {
        if (n.size() == 1) return n[0];
        if (n.size() == 2) return ChatModel::tr("%1 and %2").arg(n[0], n[1]);
        if (n.size() == 3) return ChatModel::tr("%1, %2 and %3").arg(n[0], n[1], n[2]);
        return ChatModel::tr("%1, %2 and %3 others").arg(n[0], n[1], QString::number(n.size() - 2));
    }
    void person(const QString& name, bool joined) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const int last = int(rows.size()) - 1;
        const bool open = last >= 0 && people.number == first + last && now - people.at < kPeopleGap;
        // Out and in again straight away is one event, not two.
        if (open && joined && !people.joined && people.names == QStringList{name}) {
            people.joined = people.back = true;
        } else if (open && people.joined == joined && !people.back) {
            people.names.append(name);
        } else {
            people = {-1, joined, false, {name}, now};
        }
        const QString who = nameList(people.names);
        const QString text = people.back ? ChatModel::tr("%1 came back").arg(who)
                             : joined    ? ChatModel::tr("%1 joined").arg(who)
                                         : ChatModel::tr("%1 left").arg(who);
        people.at = now;
        if (people.number >= 0) {
            ChatRow& r = rows[last];
            r.text = text;
            r.richReady = false;
            changed(last, {TextRole, RichTextRole});
        } else {
            people.number = first + system(text);
        }
    }
    int system(const QString& text) {
        ChatRow r;
        r.kind = ChatRow::System;
        r.id = QStringLiteral("sys-%1").arg(++counter);
        r.at = QDateTime::currentMSecsSinceEpoch();
        r.text = text;
        return append(std::move(r));
    }

    void expireTypists() {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto before = typists.size();
        for (auto i = typists.begin(); i != typists.end();)
            i = i->until < now ? typists.erase(i) : std::next(i);
        if (typists.isEmpty()) typingTimer.stop();
        if (typists.size() != before) emit q->typingChanged();
    }
    void stopTyping() {
        quietTimer.stop();
        if (std::exchange(typingOn, false) && link && link->online())
            link->typing(false);
    }

    // --- seen and unread

    void updateSeenBy() {
        int n = 0;
        if (myLast >= 0)
            for (const qint64 number : std::as_const(seen))
                n += number >= myLast;
        if (n != seenBy) {
            seenBy = n;
            emit q->seenChanged();
        }
    }
    void tellSeen() {
        if (!link || !link->online())
            return;
        for (qsizetype i = rows.size() - 1; i >= 0; --i) {
            if (!isMessage(rows[i]) || rows[i].self || rows[i].legacy)
                continue;
            if (rows[i].id != lastSeenSent)
                link->seen(lastSeenSent = rows[i].id);
            return;
        }
    }
    void setNewFrom(qint64 number) {
        newFrom = number;
        if (number < 0)
            newTimer.stop();
        const int row = number < 0 ? -1 : rowOf(number);
        if (row != q->m_firstUnread) {
            q->m_firstUnread = row;
            emit q->firstUnreadChanged();
        }
    }
    void arrived(int row) {
        const qint64 number = first + row;
        ++unread;
        emit q->unreadChanged();
        emit q->messageArrived(row); // an open chat calls markRead() from here
        if (unread == 1 || (unread > 0 && newFrom < 0)) {
            newTimer.stop();
            setNewFrom(number);
        }
        emit q->messageAdded(rowOf(number));
    }
    void mineAdded(int row) {
        setNewFrom(-1);
        myLast = first + row;
        updateSeenBy();
        emit q->messageAdded(row);
    }

    // --- sending

    void transmit(int row) {
        ChatRow& r = rows[row];
        const ChatLink::Message m{r.id, {}, r.sender, r.text, r.film, r.replyId, r.replySender, r.replyText,
                                  r.kind == ChatRow::Image ? r.share : QString()};
        const bool sent = link && link->online() && link->send(m);
        const QString state = r.kind != ChatRow::Text ? r.state : sent ? QString() : QStringLiteral("waiting");
        if (!sent && r.kind == ChatRow::Text)
            outbox.append(r.id);
        if (state != r.state) {
            r.state = state;
            changed(row, {FileStateRole});
        }
    }
    ChatRow mine(ChatRow::Kind kind) const {
        ChatRow r;
        r.kind = kind;
        r.self = r.outgoing = true;
        r.id = newId();
        r.at = QDateTime::currentMSecsSinceEpoch();
        r.sender = ChatText::cleanLine(link->myName(), ChatText::kMaxName, ChatModel::tr("You"));
        r.film = saneFilmTime(link->filmTime());
        return r;
    }
    bool canSendFiles() {
        if (!link || !inRoom)
            return false;
        if (!link->online())
            toast(ChatModel::tr("You are not connected right now. Try again in a moment."), "warn");
        else if (!link->someoneHere())
            toast(ChatModel::tr("Nobody is here to receive this yet."), "warn");
        else
            return true;
        return false;
    }
    static void toast(const QString& text, const char* kind) { App::instance()->toast(text, QString::fromLatin1(kind)); }

    void sendPicture(const ChatPictures::Result& p, double film) {
        const QString share = link->sendFile(p.path);
        if (share.isEmpty()) {
            toast(ChatModel::tr("The picture could not be sent. Try again in a moment."), "bad");
            QFile::remove(p.path);
            return;
        }
        ChatRow r = mine(ChatRow::Image);
        r.film = film;
        r.share = share;
        r.path = p.path;
        r.fileName = QFileInfo(p.path).fileName();
        r.size = p.bytes;
        r.imageSize = p.size;
        r.state = QStringLiteral("waiting");
        const int row = append(std::move(r));
        transmit(row);
        if (history) history->add(rows[row]);
        mineAdded(row);
    }
    void sendAsFile(const QString& path) {
        const QFileInfo info(path);
        const QString share = link->sendFile(path);
        if (share.isEmpty()) {
            toast(ChatModel::tr("\"%1\" could not be sent. Check that the file still exists and is not open in another program.")
                          .arg(info.fileName()), "bad");
            return;
        }
        ChatRow r = mine(ChatRow::File);
        r.id = r.share = share; // the same id on both sides, so others can react to it
        r.path = path;
        r.fileName = ChatText::cleanLine(info.fileName(), 200, ChatModel::tr("File"));
        r.size = info.size();
        r.state = QStringLiteral("waiting");
        const int row = append(std::move(r));
        if (history) history->add(rows[row]);
        mineAdded(row);
    }
    // Runs `work` on the worker and `then` here, unless the room is over by then.
    template <class Work, class Then>
    void later(Work work, Then then) {
        worker.start([this, room = room, work = std::move(work), then = std::move(then)]() mutable {
            auto result = work();
            QMetaObject::invokeMethod(q, [this, room, result = std::move(result), then = std::move(then)]() mutable {
                if (room == this->room && inRoom)
                    then(std::move(result));
            }, Qt::QueuedConnection);
        });
    }

    // --- pictures from others

    void setShare(int row, const QString& share) {
        rows[row].share = share;
        byShare.insert(share, first + row);
    }
    void loadPicture(int row, bool asked) {
        ChatRow& r = rows[row];
        if (r.state != u"offered" || r.size <= 0)
            return;
        if (!asked) {
            // By itself only small ones, only with the user's setting, and only when message and
            // file come from the same person.
            if (!Settings::instance()->loadChatImages() || r.size > ChatPictures::kMaxFile)
                return;
            const QString owner = link->fileOwner(r.share);
            const bool same = !owner.isEmpty() && !r.pid.isEmpty() ? owner == r.pid : plainName(r.shareFrom) == plainName(r.sender);
            if (!same)
                return;
        }
        r.state = QStringLiteral("moving");
        changed(row, {FileStateRole});
        link->acceptFile(r.share, pictures());
    }
    void pictureArrived(int row, const QString& path) {
        const QString id = rows[row].id, folder = pictures();
        later([path, folder] {
            const auto p = ChatPictures::take(path, folder);
            QFile::remove(path); // ours is a clean copy
            return p;
        }, [this, id](const ChatPictures::Result& p) {
            const int row = rowOfId(id);
            if (row < 0)
                return;
            ChatRow& r = rows[row];
            r.state = p.path.isEmpty() ? QStringLiteral("failed") : QStringLiteral("done");
            r.path = p.path;
            r.progress = p.path.isEmpty() ? 0.0 : 1.0;
            if (p.size.isValid()) r.imageSize = p.size;
            changed(row);
            if (history) history->fileState(r);
        });
    }

    void deletePictures() {
        for (const auto& r : std::as_const(rows))
            if (r.kind == ChatRow::Image && r.path.startsWith(pictures() + '/'))
                QFile::remove(r.path);
    }
};

ChatModel::ChatModel(QObject* parent) : QAbstractListModel(parent), d(new Private(this)) {}
ChatModel::~ChatModel() { d->worker.waitForDone(2000); }

int ChatModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(d->rows.size()); }

QVariant ChatModel::data(const QModelIndex& i, int role) const {
    if (i.row() < 0 || i.row() >= d->rows.size())
        return {};
    return d->value(d->rows[i.row()], role == Qt::DisplayRole ? int(TextRole) : role);
}

QHash<int, QByteArray> ChatModel::roleNames() const {
    static const QHash<int, QByteArray> names{
            {MsgIdRole, "msgId"}, {KindRole, "kind"}, {SenderRole, "sender"}, {IsSelfRole, "isSelf"}, {ColorRole, "color"},
            {FirstOfGroupRole, "firstOfGroup"}, {TextRole, "text"}, {RichTextRole, "richText"}, {RightToLeftRole, "rightToLeft"},
            {BigEmojiRole, "bigEmoji"}, {TimeRole, "time"}, {FilmTimeRole, "filmTime"}, {ReplySenderRole, "replySender"},
            {ReplyTextRole, "replyText"}, {ReplyIdRole, "replyId"}, {ReactionsRole, "reactions"}, {FileNameRole, "fileName"},
            {FileSizeRole, "fileSize"}, {ProgressRole, "progress"}, {FileStateRole, "fileState"}, {FileUrlRole, "fileUrl"},
            {ImageSizeRole, "imageSize"}};
    return names;
}

int ChatModel::unread() const { return d->unread; }
int ChatModel::seenBy() const { return d->seenBy; }
QStringList ChatModel::typing() const {
    QStringList names;
    for (const auto& t : std::as_const(d->typists))
        names.append(t.name);
    return names;
}
int ChatModel::indexOf(const QString& id) const { return d->rowOfId(id); }

QVariantMap ChatModel::at(int row) const {
    QVariantMap out;
    if (row < 0 || row >= d->rows.size())
        return out;
    const auto names = roleNames();
    for (auto i = names.cbegin(); i != names.cend(); ++i)
        out.insert(QString::fromLatin1(i.value()), d->value(d->rows[row], i.key()));
    return out;
}

// ---------------------------------------------------------------- the room

void ChatModel::setLink(ChatLink* link) { d->link = link; }

void ChatModel::beginRoom() {
    ++d->room;
    if (d->history)
        d->history->close();
    d->inRoom = true;
    d->reset();
}

void ChatModel::openHistory(const QString& roomKey, bool isCode) {
    if (!d->inRoom || !Settings::instance()->keepChatHistory())
        return;
    d->store().open(roomKey, isCode, [this](QList<ChatRow> rows) {
        d->prepend(std::move(rows));
    });
    // What was said before the room was known belongs in the file too.
    for (const auto& r : std::as_const(d->rows))
        if (isMessage(r))
            d->history->add(r);
    static bool pruned = false;
    if (!std::exchange(pruned, true))
        d->worker.start([folder = d->pictures()] { ChatPictures::prune(folder, 300LL * 1024 * 1024); });
}

void ChatModel::closeHistory() { if (d->history) d->history->close(); }

bool ChatModel::historyOpen() const { return d->history && d->history->isOpen(); }

void ChatModel::endRoom(bool clear) {
    if (!d->inRoom)
        return;
    if (d->history)
        d->history->close();
    // Nothing is kept: the pictures of this evening go too.
    if (!Settings::instance()->keepChatHistory())
        d->deletePictures();
    d->inRoom = false;
    ++d->room;
    d->setNewFrom(-1);
    if (!d->typists.isEmpty()) {
        d->typists.clear();
        emit typingChanged();
    }
    d->typingOn = false;
    d->quietTimer.stop();
    if (clear)
        d->reset();
}

void ChatModel::shutdown(int waitMs) {
    endRoom(false);
    if (d->history)
        d->history->flush(qMax(1, waitMs));
    d->worker.waitForDone(waitMs);
}

void ChatModel::backOnline() {
    const QStringList waiting = std::exchange(d->outbox, {});
    for (const auto& id : waiting)
        if (const int row = d->rowOfId(id); row >= 0)
            d->transmit(row);
}

void ChatModel::filmLengthChanged() {
    bool any = false;
    for (const auto& r : std::as_const(d->rows))
        if (r.times) {
            r.richReady = false;
            any = true;
        }
    if (any)
        emit dataChanged(index(0), index(rowCount() - 1), {RichTextRole});
}

void ChatModel::colorsChanged() {
    if (!d->rows.isEmpty())
        emit dataChanged(index(0), index(rowCount() - 1), {ColorRole});
}

// ---------------------------------------------------------------- from others

void ChatModel::receive(const ChatLink::Message& m) {
    if (!d->inRoom)
        return;
    ChatRow r;
    r.at = QDateTime::currentMSecsSinceEpoch();
    r.pid = m.pid;
    r.film = saneFilmTime(m.film);
    if (r.film < 0 && d->link)
        r.film = saneFilmTime(d->link->filmTime()); // 1.x does not say; we are in step with them anyway
    QString sender = m.sender, text = m.text;
    if (text.startsWith(u"FILE|")) {
        // Early versions told about files this way: FILE|sender|name|path|size. The path is theirs
        // and must never be opened here.
        const QStringList parts = text.first(qMin<qsizetype>(text.size(), 4096)).split(u'|');
        if (parts.size() >= 5) {
            r.kind = ChatRow::File;
            r.legacy = true;
            r.id = "old-" + newId();
            r.sender = ChatText::cleanLine(parts[1], ChatText::kMaxName, tr("Guest"));
            QString name = parts[2];
            name = name.mid(qMax(name.lastIndexOf(u'/'), name.lastIndexOf(u'\\')) + 1);
            r.fileName = ChatText::cleanLine(name, 200, tr("File"));
            r.size = qBound<qint64>(0, parts[4].toLongLong(), kMaxShare);
            r.state = QStringLiteral("done");
            r.progress = 1.0;
            const int row = d->append(std::move(r));
            if (d->history) d->history->add(d->rows[row]);
            d->arrived(row);
            return;
        }
    }
    // Before 1.3 the name was part of the text: "nick: text". A 2.x host knows who it was as well.
    const qsizetype colon = text.indexOf(QStringLiteral(": "));
    if (colon > 0 && colon < 64 && (sender.isEmpty() || (m.id.isEmpty() && text.first(colon) == sender))) {
        sender = text.first(colon);
        text = text.mid(colon + 2);
    }
    r.sender = ChatText::cleanLine(sender, ChatText::kMaxName, tr("Guest"));
    r.text = ChatText::clean(text);
    r.legacy = m.id.isEmpty();
    r.id = r.legacy ? "old-" + newId() : m.id.left(64);
    if (const int known = d->rowOfId(r.id); known >= 0) {
        // Seen before: a repeat. The same id from somebody else is not theirs to use.
        if (d->rows[known].sender == r.sender && !d->rows[known].self && d->rows[known].kind != ChatRow::File)
            return;
        r.id = "old-" + newId();
        r.legacy = true;
    }
    if (!m.replyId.isEmpty() || !m.replyText.isEmpty()) {
        r.replyId = m.replyId.left(64);
        r.replySender = ChatText::cleanLine(m.replySender, ChatText::kMaxName);
        r.replyText = ChatText::cleanLine(m.replyText, 120);
        // What was really said wins over what the reply claims.
        if (const int o = d->rowOfId(r.replyId); o >= 0 && isMessage(d->rows[o])) {
            r.replySender = d->rows[o].sender;
            r.replyText = ChatText::cleanLine(d->rows[o].text, 120,
                    d->rows[o].kind == ChatRow::Image ? tr("Picture") : d->rows[o].fileName);
        }
    }
    if (d->typists.remove(r.pid))
        emit typingChanged();
    if (!m.image.isEmpty()) {
        const QString share = m.image.left(64);
        const int offer = d->rowOfShare(share);
        r.kind = ChatRow::Image;
        r.share = share;
        r.state = QStringLiteral("waiting");
        if (offer >= 0) {
            // The file came first and is shown as a plain offer: turn that line into the picture.
            ChatRow& f = d->rows[offer];
            if (f.kind != ChatRow::File || f.outgoing || f.state != u"offered" || plainName(f.sender) != plainName(r.sender))
                return;
            d->byId.remove(f.id);
            if (d->history) d->history->forget(f.id);
            f.kind = ChatRow::Image;
            f.id = r.id;
            f.pid = r.pid;
            f.shareFrom = std::exchange(f.sender, r.sender);
            f.text = r.text;
            f.film = r.film;
            f.replyId = r.replyId;
            f.replySender = r.replySender;
            f.replyText = r.replyText;
            f.imageSize = ChatPictures::sizeHint(f.fileName);
            f.richReady = false;
            Private::prepare(f);
            d->byId.insert(f.id, d->first + offer);
            d->changed(offer);
            if (d->history) d->history->add(f);
            d->loadPicture(offer, false);
            return;
        }
    } else if (r.text.isEmpty()) {
        return;
    }
    const QString pid = r.pid;
    const int row = d->append(std::move(r));
    if (d->history) d->history->add(d->rows[row]);
    if (!pid.isEmpty()) { // whoever writes has read what is above
        d->seen[pid] = d->first + row;
        d->updateSeenBy();
    }
    d->arrived(row);
}

void ChatModel::receiveReaction(const QString& msgId, const QString& emoji, bool on, const QString& pid, const QString& name) {
    Q_UNUSED(pid);
    const int row = d->rowOfId(msgId);
    if (row < 0 || !isMessage(d->rows[row]) || !ChatText::isEmoji(emoji))
        return;
    const QString who = ChatText::cleanLine(name, ChatText::kMaxName, tr("Guest"));
    auto& list = d->rows[row].reactions;
    auto r = std::find_if(list.begin(), list.end(), [&](const auto& x) { return x.emoji == emoji; });
    if (on) {
        if (r == list.end()) {
            if (list.size() >= kMaxReactions)
                return;
            list.append({emoji, {}, false});
            r = list.end() - 1;
        }
        if (r->who.contains(who) || r->who.size() >= 100)
            return;
        r->who.append(who);
    } else {
        if (r == list.end() || !r->who.removeOne(who))
            return;
        if (r->who.isEmpty() && !r->mine)
            list.erase(r);
    }
    if (d->history) d->history->reaction(msgId, emoji, on, who, false);
    d->changed(row, {ReactionsRole});
}

void ChatModel::receiveTyping(const QString& pid, const QString& name, bool on) {
    if (!d->inRoom || pid.isEmpty())
        return;
    if (on) {
        if (d->typists.size() >= 32 && !d->typists.contains(pid))
            return;
        const bool known = d->typists.contains(pid);
        d->typists[pid] = {ChatText::cleanLine(name, ChatText::kMaxName, tr("Guest")), QDateTime::currentMSecsSinceEpoch() + 6000};
        if (!d->typingTimer.isActive()) d->typingTimer.start();
        if (!known) emit typingChanged();
    } else if (d->typists.remove(pid)) {
        emit typingChanged();
    }
}

void ChatModel::receiveSeen(const QString& pid, const QString& msgId) {
    const auto i = d->byId.constFind(msgId);
    if (pid.isEmpty() || i == d->byId.cend() || (d->seen.size() >= 256 && !d->seen.contains(pid)))
        return;
    qint64& at = d->seen[pid];
    at = qMax(at, *i);
    d->updateSeenBy();
}

void ChatModel::receiveShare(const Share& s) {
    if (!d->inRoom || s.id.isEmpty())
        return;
    int row = d->rowOfShare(s.id);
    if (row < 0) {
        if (d->forgotten.contains(s.id))
            return;
        if (s.outgoing || s.failed || s.done || s.id.size() > 64 || d->byId.contains(s.id))
            return;
        ChatRow r;
        r.kind = ChatRow::File;
        r.id = r.share = s.id;
        r.at = QDateTime::currentMSecsSinceEpoch();
        r.pid = d->link ? d->link->fileOwner(s.id) : QString();
        r.sender = ChatText::cleanLine(s.sender, ChatText::kMaxName, tr("Guest"));
        r.film = d->link ? saneFilmTime(d->link->filmTime()) : -1.0;
        r.fileName = ChatText::cleanLine(s.name, 200, tr("File"));
        r.size = s.size;
        r.state = QStringLiteral("offered");
        row = d->append(std::move(r));
        if (d->history) d->history->add(d->rows[row]);
        d->arrived(row);
        return;
    }
    ChatRow& r = d->rows[row];
    if (r.state == u"declined" || r.state == u"done")
        return;
    const QString before = r.state;
    if (r.kind == ChatRow::Image && !r.outgoing && r.state == u"waiting") {
        r.fileName = ChatText::cleanLine(s.name, 200, tr("Picture"));
        r.shareFrom = ChatText::cleanLine(s.sender, ChatText::kMaxName);
        r.size = s.size;
        r.imageSize = ChatPictures::sizeHint(r.fileName);
        r.state = QStringLiteral("offered");
        d->changed(row);
        d->loadPicture(row, false);
        return;
    }
    const double progress = s.size > 0 ? qBound(0.0, double(s.moved) / double(s.size), 1.0) : 0.0;
    if (s.failed) {
        r.state = QStringLiteral("failed");
        r.progress = 0.0;
    } else if (s.done) {
        if (r.kind == ChatRow::Image && !r.outgoing) {
            r.progress = 1.0;
            d->changed(row, {ProgressRole});
            d->pictureArrived(row, s.path);
            return;
        }
        r.state = QStringLiteral("done");
        r.progress = 1.0;
        if (!s.path.isEmpty())
            r.path = s.path;
    } else {
        // Pieces come many times a second; the bar only needs to move when it can be seen to.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const bool moving = r.outgoing && r.state == u"waiting" && s.moved > 0;
        if (moving)
            r.state = QStringLiteral("moving");
        if (!moving && (progress - r.progress < 0.01 || now - d->progressAt.value(s.id) < 50))
            return;
        d->progressAt[s.id] = now;
        r.progress = progress;
        d->changed(row, moving ? QList<int>{ProgressRole, FileStateRole} : QList<int>{ProgressRole});
        return;
    }
    d->progressAt.remove(s.id);
    if (d->history) d->history->fileState(r);
    d->changed(row);
    if (r.outgoing && s.failed && before != u"failed")
        d->toast(r.kind == ChatRow::Image ? tr("The picture was not sent. Press retry to try again.")
                                          : tr("\"%1\" was not sent. Press retry to try again.").arg(r.fileName), "bad");
}

void ChatModel::personJoined(const QString& name) { if (d->inRoom) d->person(name, true); }
void ChatModel::personLeft(const QString& pid, const QString& name) {
    if (d->typists.remove(pid))
        emit typingChanged();
    if (!d->inRoom)
        return;
    // Pictures that were announced but never came.
    for (qsizetype i = d->rows.size() - 1; i >= 0 && i > d->rows.size() - 200 && !pid.isEmpty(); --i) {
        ChatRow& r = d->rows[i];
        if (r.kind == ChatRow::Image && !r.outgoing && r.pid == pid && r.state == u"waiting") {
            r.state = QStringLiteral("failed");
            d->changed(int(i), {FileStateRole});
        }
    }
    d->person(name, false);
}
void ChatModel::addSystemLine(const QString& text) { if (d->inRoom) d->system(text); }

// ---------------------------------------------------------------- from me

void ChatModel::send(const QString& raw, const QString& replyTo) {
    if (!d->inRoom || !d->link)
        return;
    d->stopTyping();
    // Very long texts go out in pieces instead of losing their end.
    QString rest = raw.trimmed();
    QString reply = replyTo;
    for (int piece = 0; piece < 16 && !rest.isEmpty(); ++piece) {
        // What others accept: 4000 characters and 8 KB, which some scripts reach much sooner.
        qsizetype most = qMin<qsizetype>(rest.size(), ChatText::kMaxMessage);
        while (QStringView(rest).first(most).toUtf8().size() > kMaxBytes)
            most = most * 3 / 4;
        qsizetype n = most;
        if (n < rest.size()) {
            n = qMax(rest.lastIndexOf(u'\n', most - 1), rest.lastIndexOf(u' ', most - 1));
            if (n < most / 2)
                n = most - (rest[most - 1].isHighSurrogate() ? 1 : 0);
        }
        const QString text = ChatText::clean(rest.first(n));
        rest = rest.mid(n).trimmed();
        if (text.isEmpty())
            continue;
        ChatRow r = d->mine(ChatRow::Text);
        r.outgoing = false;
        r.text = text;
        if (const int o = d->rowOfId(std::exchange(reply, {})); o >= 0 && isMessage(d->rows[o])) {
            const ChatRow& to = d->rows[o];
            r.replyId = to.legacy ? QString() : to.id;
            r.replySender = to.sender;
            r.replyText = ChatText::cleanLine(to.text, 120, to.kind == ChatRow::Image ? tr("Picture") : to.fileName);
        }
        const int row = d->append(std::move(r));
        d->transmit(row);
        if (d->history) d->history->add(d->rows[row]);
        d->mineAdded(row);
    }
}

void ChatModel::toggleReaction(const QString& msgId, const QString& emoji) {
    const int row = d->rowOfId(msgId);
    if (row < 0 || !isMessage(d->rows[row]) || !ChatText::isEmoji(emoji) || emoji.toUtf8().size() > 32)
        return;
    auto& list = d->rows[row].reactions;
    auto r = std::find_if(list.begin(), list.end(), [&](const auto& x) { return x.emoji == emoji; });
    if (r == list.end()) {
        if (list.size() >= kMaxReactions)
            return;
        list.append({emoji, {}, false});
        r = list.end() - 1;
    }
    const bool on = r->mine = !r->mine;
    if (!on && r->who.isEmpty())
        list.erase(r);
    if (d->link && !d->rows[row].legacy)
        d->link->react(msgId, emoji, on);
    if (d->history) d->history->reaction(msgId, emoji, on, QString(), true);
    d->changed(row, {ReactionsRole});
}

void ChatModel::userTyping() {
    if (!d->inRoom || !d->link || !d->link->online())
        return;
    d->quietTimer.start();
    if (d->typingOn && d->typingSent.isValid() && d->typingSent.elapsed() < 3000)
        return;
    d->typingOn = true;
    d->typingSent.start();
    d->link->typing(true);
}

void ChatModel::sendFile(const QString& given) {
    const QUrl url(given);
    const QString path = url.isLocalFile() ? url.toLocalFile() : given.trimmed();
    if (path.isEmpty() || !d->canSendFiles())
        return;
    struct Look { bool file = false, readable = false; qint64 size = 0; ChatPictures::Result picture; };
    const double film = saneFilmTime(d->link->filmTime());
    d->later([path, folder = d->pictures()] {
        Look look;
        const QFileInfo info(path);
        look.file = info.isFile();
        look.size = info.size();
        QFile f(path);
        look.readable = look.file && f.open(QIODevice::ReadOnly);
        if (look.readable && look.size > 0 && look.size <= ChatPictures::kMaxFile &&
            !ChatPictures::formatOf(f.read(16)).isEmpty())
            look.picture = ChatPictures::take(path, folder);
        return look;
    }, [this, path, film](const Look& look) {
        const QString name = QFileInfo(path).fileName();
        if (!look.readable)
            d->toast(look.file ? tr("\"%1\" cannot be opened. Close other programs that use it, then try again.").arg(name)
                               : tr("\"%1\" was not found. It may have been moved or deleted.").arg(name), "bad");
        else if (look.size <= 0)
            d->toast(tr("\"%1\" is empty, so there is nothing to send.").arg(name), "warn");
        else if (look.size > kMaxShare)
            d->toast(tr("\"%1\" is too big. Files can be up to 2 GB.").arg(name), "warn");
        else if (!d->canSendFiles())
            return;
        else if (!look.picture.path.isEmpty())
            d->sendPicture(look.picture, film);
        else
            d->sendAsFile(path);
    });
}

void ChatModel::sendImage(const QImage& image) {
    if (image.isNull() || !d->canSendFiles())
        return;
    const double film = saneFilmTime(d->link->filmTime());
    d->later([image, folder = d->pictures()] { return ChatPictures::save(image, folder, QStringLiteral("picture")); },
             [this, film](const ChatPictures::Result& p) {
                 if (p.path.isEmpty())
                     d->toast(tr("That picture could not be used. Save it as a file and send the file."), "bad");
                 else
                     d->sendPicture(p, film);
             });
}

void ChatModel::sendMoment() {
    if (!d->canSendFiles())
        return;
    const double film = saneFilmTime(d->link->filmTime());
    const int room = d->room;
    d->link->grabFrame([this, film, room](const QImage& frame) {
        if (room != d->room)
            return;
        if (frame.isNull()) {
            d->toast(tr("There is no picture to share. Open a film first."), "warn");
            return;
        }
        d->later([frame, folder = d->pictures()] { return ChatPictures::save(frame, folder, QStringLiteral("moment")); },
                 [this, film](const ChatPictures::Result& p) {
                     if (p.path.isEmpty())
                         d->toast(tr("The picture could not be saved. Check that your disk has free space."), "bad");
                     else
                         d->sendPicture(p, film);
                 });
    });
}

void ChatModel::acceptFile(const QString& msgId) {
    const int row = d->rowOfId(msgId);
    if (row < 0 || !d->link || d->rows[row].outgoing || d->rows[row].state != u"offered")
        return;
    if (d->rows[row].kind == ChatRow::Image) {
        d->loadPicture(row, true);
        return;
    }
    d->rows[row].state = QStringLiteral("moving");
    d->changed(row, {FileStateRole});
    const QString share = d->rows[row].share;
    d->link->acceptFile(share, QString()); // may finish at once, if everything is here already
}

void ChatModel::declineFile(const QString& msgId) {
    const int row = d->rowOfId(msgId);
    if (row < 0 || !d->link || d->rows[row].outgoing ||
        (d->rows[row].state != u"offered" && d->rows[row].state != u"moving"))
        return;
    d->rows[row].state = QStringLiteral("declined"); // first: the core reports a stopped transfer as failed
    d->rows[row].progress = 0.0;
    const QString share = d->rows[row].share;
    d->link->declineFile(share);
    d->changed(row, {FileStateRole, ProgressRole});
    if (d->history) d->history->fileState(d->rows[row]);
}

void ChatModel::retryFile(const QString& msgId) {
    int row = d->rowOfId(msgId);
    if (row < 0 || d->rows[row].state != u"failed")
        return;
    if (!d->rows[row].outgoing || d->rows[row].path.isEmpty()) {
        d->toast(d->rows[row].self ? tr("The file is no longer there. Send it again from its new place.")
                                   : tr("Ask %1 to send it again.").arg(d->rows[row].sender), "info");
        return;
    }
    if (!d->canSendFiles())
        return;
    const QString share = d->link->sendFile(d->rows[row].path);
    if (share.isEmpty()) {
        d->toast(tr("\"%1\" could not be sent. Check that the file still exists.").arg(d->rows[row].fileName), "bad");
        return;
    }
    ChatRow& r = d->rows[row];
    d->byShare.remove(r.share);
    d->byId.remove(r.id);
    if (d->history) d->history->forget(r.id);
    d->setShare(row, share);
    r.id = r.kind == ChatRow::Image ? newId() : share; // others already know the old one as failed
    d->byId.insert(r.id, d->first + row);
    r.state = QStringLiteral("waiting");
    r.progress = 0.0;
    d->changed(row);
    if (r.kind == ChatRow::Image)
        d->transmit(row);
    if (d->history) d->history->add(r);
}

void ChatModel::openFile(const QString& msgId) {
    const int row = d->rowOfId(msgId);
    if (row < 0 || d->rows[row].path.isEmpty() || (d->rows[row].state != u"done" && !d->rows[row].outgoing))
        return;
    const QString path = d->rows[row].path;
    // Subtitles for the film that is open go straight into it.
    static const QSet<QString> subtitles{"srt", "ass", "ssa", "vtt", "sub"};
    if (subtitles.contains(QFileInfo(path).suffix().toLower()) && MpvPlayer::instance()->hasMedia()) {
        MpvPlayer::instance()->addSubtitle(path);
        return;
    }
    static const QSet<QString> films{"mkv", "mp4", "avi", "mov", "webm", "m4v", "wmv", "flv", "ts", "m2ts", "mpg", "mpeg",
                                     "mp3", "flac", "m4a", "ogg", "opus", "wav"};
    if (films.contains(QFileInfo(path).suffix().toLower()))
        Control::instance()->open(path);
    else
        App::instance()->openPath(path); // decides what is safe to open
}

void ChatModel::showFile(const QString& msgId) {
    const int row = d->rowOfId(msgId);
    if (row >= 0 && !d->rows[row].path.isEmpty() && (d->rows[row].state == u"done" || d->rows[row].outgoing))
        App::instance()->showInFolder(d->rows[row].path);
}

void ChatModel::markRead() {
    if (d->unread) {
        d->unread = 0;
        emit unreadChanged();
        if (d->newFrom >= 0 && !d->newTimer.isActive()) // not again for every line of a lively chat
            d->newTimer.start();
    }
    if (d->inRoom && !d->seenTimer.isActive())
        d->seenTimer.start();
}

void ChatModel::clearHistory() {
    d->store().removeAll(); // a room that is open goes on writing, into a new file
    d->worker.start([folder = d->pictures(), until = QDateTime::currentDateTime()] {
        for (const auto& f : QDir(folder).entryInfoList(QDir::Files))
            if (f.lastModified() <= until) // not a picture that is just coming in
                QFile::remove(f.filePath());
    });
    if (!d->inRoom) {
        d->reset();
        return;
    }
    d->deletePictures();
    QSet<QString> gone;
    for (const auto& r : std::as_const(d->rows)) {
        if (r.share.isEmpty())
            continue;
        gone.insert(r.share);
        if (!r.outgoing && r.state == u"offered" && d->link) // nobody could answer it any more
            d->link->declineFile(r.share);
    }
    d->reset();
    d->forgotten = std::move(gone);
}
