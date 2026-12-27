#include "ChatHistory.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>

#include "ChatText.h"

namespace {
constexpr int kMaxRooms = 200;
constexpr int kMaxLine = 64 * 1024;

QByteArray lineOf(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'; }

QJsonObject toJson(const ChatRow& r) {
    QJsonObject o{{"id", r.id}, {"t", r.at}, {"s", r.sender}};
    if (r.kind == ChatRow::File) o["k"] = "file";
    if (r.kind == ChatRow::Image) o["k"] = "image";
    if (r.self) o["me"] = true;
    if (!r.text.isEmpty()) o["x"] = r.text;
    if (r.film >= 0) o["f"] = r.film;
    if (!r.replyId.isEmpty() || !r.replyText.isEmpty()) {
        o["ri"] = r.replyId;
        o["rs"] = r.replySender;
        o["rx"] = r.replyText;
    }
    if (!r.fileName.isEmpty()) o["n"] = r.fileName;
    if (r.size > 0) o["z"] = r.size;
    if (!r.path.isEmpty()) o["p"] = r.path;
    if (!r.state.isEmpty()) o["st"] = r.state;
    if (r.imageSize.isValid()) {
        o["w"] = r.imageSize.width();
        o["h"] = r.imageSize.height();
    }
    if (!r.reactions.isEmpty()) {
        QJsonArray list;
        for (const auto& x : r.reactions)
            list.append(QJsonObject{{"e", x.emoji}, {"me", x.mine}, {"who", QJsonArray::fromStringList(x.who)}});
        o["re"] = list;
    }
    return o;
}
} // namespace

// Everything here runs on the worker thread.
struct ChatHistory::Disk {
    QString folder, file;
    QByteArray salt;

    void makeSalt() {
        if (!salt.isEmpty())
            return;
        QDir().mkpath(folder);
        QFile f(folder + "/salt");
        if (f.open(QIODevice::ReadOnly))
            salt = f.read(64);
        f.close();
        if (salt.size() >= 32)
            return;
        salt.resize(32);
        QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(salt.data()), salt.size() / 4);
        QSaveFile out(folder + "/salt");
        if (out.open(QIODevice::WriteOnly)) {
            out.write(salt);
            out.commit();
        }
    }
    QString fileFor(const QString& key, bool isCode) {
        makeSalt();
        const QByteArray name = isCode ? QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, key.toUtf8(), salt, 100000, 16)
                                       : QMessageAuthenticationCode::hash(key.toUtf8(), salt, QCryptographicHash::Sha256).first(16);
        return folder + "/" + QString::fromLatin1(name.toHex()) + ".jsonl";
    }
    // Reads the newest part, and rewrites the file when it is too long or damaged.
    QList<ChatRow> load() {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly))
            return {};
        const qint64 size = f.size();
        const bool cut = size > kMaxBytes;
        if (cut) {
            f.seek(size - kMaxBytes);
            f.readLine(); // the rest of a line cut in the middle
        }
        int damaged = 0;
        QList<ChatRow> rows = parse(f.readAll(), &damaged);
        f.close();
        const bool tooMany = rows.size() > kMaxRows;
        if (tooMany)
            rows.remove(0, rows.size() - kMaxRows);
        if (cut || tooMany || damaged) {
            QSaveFile out(file);
            if (out.open(QIODevice::WriteOnly)) {
                for (const auto& r : std::as_const(rows))
                    out.write(line(r));
                out.commit();
            }
        }
        return rows;
    }
    void append(const QByteArray& data) {
        if (file.isEmpty() || data.isEmpty())
            return;
        QDir().mkpath(folder);
        QFile f(file);
        if (!f.open(QIODevice::ReadWrite))
            return;
        // A crash may have left half a line; do not glue ours to it.
        if (f.size() > 0 && f.seek(f.size() - 1) && f.read(1) != "\n")
            f.write("\n");
        f.seek(f.size());
        f.write(data);
        const bool big = f.size() > kMaxBytes * 2;
        f.close();
        if (big)
            load();
    }
    void dropOldRooms() {
        const auto files = QDir(folder).entryInfoList({"*.jsonl"}, QDir::Files, QDir::Time);
        for (qsizetype i = kMaxRooms; i < files.size(); ++i)
            QFile::remove(files[i].filePath());
    }
};

ChatHistory::ChatHistory(const QString& folder, QObject* parent) : QObject(parent), m_disk(std::make_shared<Disk>()) {
    m_disk->folder = folder;
    m_worker.setMaxThreadCount(1); // one thread keeps reads and writes in order
    m_timer.setSingleShot(true);
    m_timer.setInterval(1000);
    connect(&m_timer, &QTimer::timeout, this, [this] { flush(); });
}

ChatHistory::~ChatHistory() {
    flush();
    m_worker.waitForDone(2000);
}

void ChatHistory::open(const QString& roomKey, bool isCode, std::function<void(QList<ChatRow>)> loaded) {
    close();
    m_key = roomKey;
    const int generation = ++m_generation;
    m_worker.start([this, disk = m_disk, roomKey, isCode, generation, loaded = std::move(loaded)] {
        disk->file = disk->fileFor(roomKey, isCode);
        disk->dropOldRooms();
        QList<ChatRow> rows = disk->load();
        QMetaObject::invokeMethod(this, [this, generation, rows = std::move(rows), loaded] {
            if (generation == m_generation) // the room may be over by now
                loaded(rows);
        }, Qt::QueuedConnection);
    });
}

void ChatHistory::close() {
    flush();
    ++m_generation;
    m_key.clear();
    m_worker.start([disk = m_disk] { disk->file.clear(); });
}

void ChatHistory::write(const QJsonObject& o) {
    if (!isOpen())
        return;
    m_waiting += lineOf(o);
    if (m_waiting.size() > 256 * 1024)
        flush();
    else if (!m_timer.isActive())
        m_timer.start();
}

void ChatHistory::add(const ChatRow& row) { write(toJson(row)); }

void ChatHistory::reaction(const QString& id, const QString& emoji, bool on, const QString& who, bool mine) {
    write({{"r", id}, {"e", emoji}, {"on", on}, {"s", who}, {"me", mine}});
}

void ChatHistory::fileState(const ChatRow& r) {
    QJsonObject o{{"u", r.id}, {"st", r.state}, {"p", r.path}};
    if (r.imageSize.isValid()) {
        o["w"] = r.imageSize.width();
        o["h"] = r.imageSize.height();
    }
    write(o);
}

void ChatHistory::forget(const QString& id) { write({{"d", id}}); }

void ChatHistory::removeRoom() {
    m_waiting.clear();
    ++m_generation; // forget a load that is still under way
    m_worker.start([disk = m_disk] { if (!disk->file.isEmpty()) QFile::remove(disk->file); });
}

void ChatHistory::removeAll() {
    m_waiting.clear();
    ++m_generation;
    m_worker.start([disk = m_disk] {
        for (const auto& f : QDir(disk->folder).entryInfoList({"*.jsonl"}, QDir::Files))
            QFile::remove(f.filePath());
    });
}

void ChatHistory::flush(int waitMs) {
    m_timer.stop();
    if (!m_waiting.isEmpty())
        m_worker.start([disk = m_disk, data = std::exchange(m_waiting, {})] { disk->append(data); });
    if (waitMs > 0)
        m_worker.waitForDone(waitMs);
}

QByteArray ChatHistory::line(const ChatRow& row) { return lineOf(toJson(row)); }

QList<ChatRow> ChatHistory::parse(const QByteArray& data, int* damaged) {
    QList<ChatRow> rows;
    QHash<QString, qsizetype> byId;
    QSet<qsizetype> gone;
    int bad = 0;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (qsizetype from = 0; from < data.size();) {
        qsizetype to = data.indexOf('\n', from);
        if (to < 0)
            to = data.size();
        const QByteArray one = data.mid(from, to - from).trimmed();
        from = to + 1;
        if (one.isEmpty())
            continue;
        const QJsonObject o = one.size() > kMaxLine ? QJsonObject() : QJsonDocument::fromJson(one).object();
        if (o.contains("d")) {
            if (const auto it = byId.constFind(o["d"].toString()); it != byId.cend()) {
                gone.insert(*it);
                byId.erase(it);
            }
            continue;
        }
        if (o.contains("r")) { // a reaction to an earlier line
            const auto it = byId.constFind(o["r"].toString());
            const QString emoji = o["e"].toString(), who = ChatText::cleanLine(o["s"].toString(), ChatText::kMaxName);
            if (it == byId.cend() || !ChatText::isEmoji(emoji))
                continue;
            auto& list = rows[*it].reactions;
            auto r = std::find_if(list.begin(), list.end(), [&](const auto& x) { return x.emoji == emoji; });
            const bool on = o["on"].toBool(), mine = o["me"].toBool();
            if (r == list.end()) {
                if (!on || list.size() >= 24)
                    continue;
                list.append({emoji, {}, false});
                r = list.end() - 1;
            }
            if (mine)
                r->mine = on;
            else if (on && !r->who.contains(who))
                r->who.append(who);
            else if (!on)
                r->who.removeAll(who);
            if (!r->mine && r->who.isEmpty())
                list.erase(r);
            continue;
        }
        const bool update = o.contains("u");
        const QString id = o[update ? "u" : "id"].toString();
        const qint64 at = o["t"].toInteger();
        if (id.isEmpty() || (!update && (at <= 0 || at > now + 86400000LL))) {
            ++bad;
            continue;
        }
        const auto known = byId.constFind(id);
        const auto files = [&o](ChatRow& r) {
            r.state = o["st"].toString();
            r.path = o["p"].toString();
            const QSize s(o["w"].toInt(), o["h"].toInt());
            if (s.width() > 0 && s.height() > 0 && s.width() < 20000 && s.height() < 20000)
                r.imageSize = s;
        };
        if (update) {
            if (known != byId.cend())
                files(rows[*known]);
            continue;
        }
        if (known != byId.cend())
            continue;
        ChatRow r;
        r.id = id;
        r.at = at;
        const QString kind = o["k"].toString();
        r.kind = kind == "file" ? ChatRow::File : kind == "image" ? ChatRow::Image : ChatRow::Text;
        r.sender = ChatText::cleanLine(o["s"].toString(), ChatText::kMaxName, QStringLiteral("Guest"));
        r.self = o["me"].toBool();
        r.text = ChatText::clean(o["x"].toString());
        r.film = o["f"].toDouble(-1.0);
        r.replyId = o["ri"].toString();
        r.replySender = ChatText::cleanLine(o["rs"].toString(), ChatText::kMaxName);
        r.replyText = ChatText::cleanLine(o["rx"].toString(), 160);
        r.fileName = ChatText::cleanLine(o["n"].toString(), 200);
        r.size = qMax<qint64>(0, o["z"].toInteger());
        files(r);
        if (r.kind == ChatRow::Text && r.text.isEmpty()) {
            ++bad;
            continue;
        }
        for (const auto& item : o["re"].toArray()) {
            const QJsonObject v = item.toObject();
            const QString emoji = v["e"].toString();
            if (!ChatText::isEmoji(emoji) || r.reactions.size() >= 24)
                continue;
            ChatRow::Reaction x{emoji, {}, v["me"].toBool()};
            for (const auto& w : v["who"].toArray())
                x.who.append(ChatText::cleanLine(w.toString(), ChatText::kMaxName, QStringLiteral("Guest")));
            if (x.mine || !x.who.isEmpty())
                r.reactions.append(x);
        }
        byId.insert(id, rows.size());
        rows.append(std::move(r));
    }
    if (!gone.isEmpty()) {
        QList<ChatRow> kept;
        for (qsizetype i = 0; i < rows.size(); ++i)
            if (!gone.contains(i))
                kept.append(std::move(rows[i]));
        rows = std::move(kept);
    }
    // A transfer that was under way when the app closed is over.
    for (auto& r : rows) {
        if (r.kind != ChatRow::File && r.kind != ChatRow::Image) {
            r.state.clear(); // "waiting" was true for the moment it was written
            continue;
        }
        if (r.state != "done" && r.state != "declined")
            r.state = "failed";
        if (!r.path.isEmpty() && !QFileInfo::exists(r.path)) {
            r.path.clear();
            if (r.kind == ChatRow::Image)
                r.state = "failed";
        }
        r.progress = r.state == "done" ? 1.0 : 0.0;
    }
    if (damaged)
        *damaged = bad;
    return rows;
}
