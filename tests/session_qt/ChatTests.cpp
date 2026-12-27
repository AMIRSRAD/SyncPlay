// ChatModel on its own, with a made-up connection.
#include "Fakes.h"

#include <QDir>
#include <QSignalSpy>

#include "ChatHistory.h"
#include "ChatModel.h"
#include "ChatPictures.h"
#include "Settings.h"

namespace {
struct Wire : ChatLink {
    bool up = true, someone = true;
    QString name = QStringLiteral("Me");
    double film = 100, length = 7200;
    QList<Message> sent;
    QStringList files, accepted, folders, declined, reactions, seenIds;
    QList<bool> typed;
    QHash<QString, QString> owners;
    QImage frame;
    int n = 0;
    bool online() const override { return up; }
    bool someoneHere() const override { return someone; }
    bool send(const Message& m) override { sent.append(m); return true; }
    QString sendFile(const QString& path) override { files.append(path); return QStringLiteral("share%1").arg(++n); }
    void acceptFile(const QString& s, const QString& folder) override { accepted.append(s); folders.append(folder); }
    void declineFile(const QString& s) override { declined.append(s); }
    QString fileOwner(const QString& s) const override { return owners.value(s); }
    void react(const QString& id, const QString& e, bool on) override { reactions.append(id + e + (on ? "+" : "-")); }
    void typing(bool on) override { typed.append(on); }
    void seen(const QString& id) override { seenIds.append(id); }
    QString myName() const override { return name; }
    double filmTime() const override { return film; }
    double filmLength() const override { return length; }
    void grabFrame(std::function<void(QImage)> done) override { done(frame); }
};
struct Room {
    Wire wire;
    ChatModel chat;
    Room() { chat.setLink(&wire); chat.beginRoom(); }
    void from(const char* pid, const char* name, const QString& text, const QString& id = {}) {
        static int n = 0;
        chat.receive({id.isEmpty() ? QStringLiteral("r%1").arg(++n) : id, pid, name, text, 50});
    }
    QVariant get(int row, int role) const { return chat.data(chat.index(row < 0 ? chat.rowCount() + row : row), role); }
    QString text(int row) const { return get(row, ChatModel::TextRole).toString(); }
    QString kind(int row) const { return get(row, ChatModel::KindRole).toString(); }
    QString state(int row) const { return get(row, ChatModel::FileStateRole).toString(); }
};
QString smallPicture(const QString& name = QStringLiteral("holiday.png")) {
    QImage i(320, 200, QImage::Format_RGB32);
    i.fill(Qt::red);
    i.save(scratch(name), "PNG");
    return scratch(name);
}
} // namespace

CASE(chat_rows) {
    Room r;
    r.from("a", "Sara", "hello");
    r.from("a", "Sara", "again");
    r.from("b", "Nima", "hi");
    r.chat.send("  mine  ");
    r.chat.send("   \n ");
    SAME(r.chat.rowCount(), 5); // the day, then four messages
    SAME(r.kind(0), QStringLiteral("day"));
    SAME(r.text(0), QStringLiteral("Today"));
    QList<bool> first;
    for (int i = 1; i < 5; ++i) first.append(r.get(i, ChatModel::FirstOfGroupRole).toBool());
    CHECK((first == QList<bool>{true, false, true, true}));
    SAME(r.text(4), QStringLiteral("mine"));
    CHECK(r.get(4, ChatModel::IsSelfRole).toBool() && !r.get(1, ChatModel::IsSelfRole).toBool());
    SAME(r.get(4, ChatModel::FilmTimeRole).toDouble(), 100.0);
    SAME(r.get(1, ChatModel::FilmTimeRole).toDouble(), 50.0);
    SAME(r.wire.sent.size(), qsizetype(1));
    SAME(r.wire.sent[0].film, 100.0);
    CHECK(r.get(1, ChatModel::ColorRole).value<QColor>() != r.get(3, ChatModel::ColorRole).value<QColor>());

    // Repeats are dropped; somebody else cannot reuse an id.
    r.from("a", "Sara", "once", "same");
    r.from("a", "Sara", "once", "same");
    SAME(r.chat.rowCount(), 6);
    r.from("b", "Nima", "fake", "same");
    SAME(r.chat.rowCount(), 7);
    SAME(r.text(r.chat.indexOf("same")), QStringLiteral("once"));
    CHECK(r.chat.at(5)["text"] == "once" && r.chat.at(99).isEmpty() && r.chat.at(-1).isEmpty());
}

CASE(chat_replies_and_reactions) {
    Room r;
    r.from("a", "Sara", "the original line", "m1");
    r.chat.send("yes", "m1");
    SAME(r.wire.sent[0].replyId, QStringLiteral("m1"));
    SAME(r.wire.sent[0].replySender, QStringLiteral("Sara"));
    SAME(r.get(-1, ChatModel::ReplyTextRole).toString(), QStringLiteral("the original line"));
    // A reply cannot put words in someone's mouth when we know what was said.
    ChatLink::Message m{"m2", "b", "Nima", "lol", 5, "m1", "Sara", "something never said"};
    r.chat.receive(m);
    SAME(r.get(-1, ChatModel::ReplyTextRole).toString(), QStringLiteral("the original line"));

    const QString up = QString::fromUtf8("👍");
    r.chat.receiveReaction("m1", up, true, "b", "Nima");
    r.chat.receiveReaction("m1", up, true, "b", "Nima");
    r.chat.toggleReaction("m1", up);
    auto list = r.get(1, ChatModel::ReactionsRole).toList();
    SAME(list.size(), qsizetype(1));
    SAME(list[0].toMap()["count"].toInt(), 2);
    CHECK(list[0].toMap()["mine"].toBool());
    SAME(list[0].toMap()["names"].toString(), QStringLiteral("You, Nima"));
    r.chat.toggleReaction("m1", up);
    r.chat.receiveReaction("m1", up, false, "b", "Nima");
    CHECK(r.get(1, ChatModel::ReactionsRole).toList().isEmpty());
    SAME(r.wire.reactions, (QStringList{"m1" + up + "+", "m1" + up + "-"}));
    r.chat.receiveReaction("m1", "<b>", true, "b", "Nima");
    r.chat.receiveReaction("nothing", up, true, "b", "Nima");
    CHECK(r.get(1, ChatModel::ReactionsRole).toList().isEmpty());
}

CASE(chat_unread_typing_seen) {
    Room r;
    QSignalSpy arrived(&r.chat, &ChatModel::messageArrived);
    r.chat.send("mine");
    SAME(r.chat.unread(), 0);
    r.chat.personJoined("Sara");
    SAME(r.chat.unread(), 0);
    r.from("a", "Sara", "one", "s1");
    r.from("a", "Sara", "two", "s2");
    SAME(r.chat.unread(), 2);
    SAME(arrived.size(), qsizetype(2));
    r.chat.markRead();
    SAME(r.chat.unread(), 0);
    CHECK(pump(1500, [&] { return r.wire.seenIds == QStringList{"s2"}; }));

    r.chat.send("did you see that?");
    SAME(r.chat.seenBy(), 0);
    const QString mine = r.wire.sent.last().id;
    r.chat.receiveSeen("a", "s2"); // an older one
    SAME(r.chat.seenBy(), 0);
    r.chat.receiveSeen("a", mine);
    r.chat.receiveSeen("a", mine);
    r.chat.receiveSeen("b", mine);
    SAME(r.chat.seenBy(), 2);
    r.chat.receiveSeen("c", "never existed");
    SAME(r.chat.seenBy(), 2);

    for (int i = 0; i < 50; ++i) r.chat.userTyping();
    SAME(r.wire.typed, (QList<bool>{true}));
    r.chat.send("x");
    SAME(r.wire.typed, (QList<bool>{true, false}));
    r.chat.receiveTyping("a", "Sara", true);
    r.chat.receiveTyping("b", "Nima", true);
    SAME(r.chat.typing().size(), qsizetype(2));
    r.from("a", "Sara", "sent it");
    SAME(r.chat.typing(), QStringList{"Nima"});
    r.chat.personLeft("b", "Nima");
    CHECK(r.chat.typing().isEmpty());
}

// Where the "New" line goes.
CASE(chat_first_unread) {
    Room r;
    QSignalSpy moved(&r.chat, &ChatModel::firstUnreadChanged);
    SAME(r.chat.firstUnread(), -1);
    r.from("a", "Sara", "one", "s1");
    r.from("a", "Sara", "two", "s2");
    SAME(r.chat.firstUnread(), r.chat.indexOf("s1"));
    SAME(moved.size(), qsizetype(1));
    // Read: the line stays a moment, also while more is said, and then goes by itself.
    r.chat.markRead();
    SAME(r.chat.firstUnread(), r.chat.indexOf("s1"));
    bool open = true;
    QObject::connect(&r.chat, &ChatModel::messageArrived, [&] { if (open) r.chat.markRead(); });
    r.from("a", "Sara", "three", "s3");
    SAME(r.chat.unread(), 0);
    SAME(r.chat.firstUnread(), r.chat.indexOf("s1"));
    // Out of sight again: the line moves to what is new now.
    open = false;
    r.from("a", "Sara", "four", "s4");
    SAME(r.chat.firstUnread(), r.chat.indexOf("s4"));
    r.chat.send("mine");
    SAME(r.chat.firstUnread(), -1);
    // An open chat never has one.
    r.chat.markRead();
    open = true;
    r.from("a", "Sara", "five", "s5");
    SAME(r.chat.firstUnread(), -1);
    open = false;
    r.chat.personJoined("Kim");
    SAME(r.chat.firstUnread(), -1);
    r.from("a", "Sara", "six", "s6");
    CHECK(r.chat.firstUnread() == r.chat.indexOf("s6") && r.chat.firstUnread() > 0);
    r.chat.markRead();
    CHECK(pump(12000, [&] { return r.chat.firstUnread() == -1; }));
    r.from("a", "Sara", "seven", "s7");
    CHECK(r.chat.firstUnread() >= 0);
    r.chat.endRoom(false);
    SAME(r.chat.firstUnread(), -1);
}

CASE(chat_people_lines) {
    Room r;
    r.chat.personJoined("Sara");
    r.chat.personJoined("Nima");
    SAME(r.text(-1), QStringLiteral("Sara and Nima joined"));
    r.chat.personJoined("Leo");
    r.chat.personJoined("Kim");
    SAME(r.text(-1), QStringLiteral("Sara, Nima and 2 others joined"));
    SAME(r.chat.rowCount(), 2);
    r.chat.personLeft("p", "Sara");
    SAME(r.text(-1), QStringLiteral("Sara left"));
    r.chat.personJoined("Sara");
    SAME(r.text(-1), QStringLiteral("Sara came back"));
    SAME(r.chat.rowCount(), 3);
    r.chat.personJoined("<b>x</b>");
    CHECK(!r.get(-1, ChatModel::RichTextRole).toString().contains("<b>"));
}

CASE(chat_offline) {
    Room r;
    r.wire.up = false;
    r.chat.send("one");
    r.chat.send("two");
    SAME(r.wire.sent.size(), qsizetype(0));
    SAME(r.state(1), QStringLiteral("waiting"));
    r.wire.up = true;
    r.chat.backOnline();
    r.chat.backOnline();
    SAME(r.wire.sent.size(), qsizetype(2));
    SAME(r.wire.sent[0].text, QStringLiteral("one"));
    SAME(r.state(1), QString());
}

CASE(chat_long_texts) {
    Room r;
    const QString words = QStringLiteral("\u4F60\u597D\u4E16\u754C ").repeated(2000); // 3 bytes a letter
    r.chat.send(words);
    QString all;
    for (const auto& m : r.wire.sent) {
        CHECK(m.text.size() <= 4000 && m.text.toUtf8().size() <= 8192);
        all += m.text + u' ';
    }
    SAME(all.trimmed().size(), words.trimmed().size()); // nothing is lost
    r.wire.sent.clear();
    r.chat.send(QString::fromUtf8("😀").repeated(4100)); // no space to break at
    for (const auto& m : r.wire.sent) CHECK(!m.text.contains(QChar::ReplacementCharacter) && !m.text.back().isHighSurrogate());
}

CASE(chat_old_apps) {
    Room r;
    r.chat.receive({{}, {}, {}, "Sara: hi there"});               // before 1.3 the name was in the text
    SAME(r.get(-1, ChatModel::SenderRole).toString(), QStringLiteral("Sara"));
    SAME(r.text(-1), QStringLiteral("hi there"));
    r.chat.receive({{}, "pid", "Sara", "Sara: known by the host too"});
    SAME(r.text(-1), QStringLiteral("known by the host too"));
    r.chat.receive({"id1", "pid", "Sara", "Sara: that is what she wrote"});
    SAME(r.text(-1), QStringLiteral("Sara: that is what she wrote"));
    r.chat.receive({{}, {}, {}, "no name at all"});
    SAME(r.text(-1), QStringLiteral("no name at all"));
    CHECK(!r.get(-1, ChatModel::SenderRole).toString().isEmpty());
    r.chat.receive({{}, {}, {}, "no name at all"}); // no id: the same words again are a new message
    SAME(r.chat.rowCount(), 6);
    r.chat.receive({{}, {}, {}, "FILE|Nima|..\\..\\film.srt|C:\\Users\\nima\\film.srt|1234"});
    SAME(r.kind(-1), QStringLiteral("file"));
    SAME(r.get(-1, ChatModel::FileNameRole).toString(), QStringLiteral("film.srt"));
    SAME(r.get(-1, ChatModel::FileSizeRole).toLongLong(), 1234);
    CHECK(r.get(-1, ChatModel::FileUrlRole).toString().isEmpty()); // a path on their PC is not ours to open
    r.chat.receive({"x1", "p", "Old", QString::fromLatin1("a\0b", 3), std::nan("")});
    SAME(r.get(-1, ChatModel::FilmTimeRole).toDouble(), 100.0);
}

CASE(chat_files) {
    Room r;
    QFile f(scratch("film.srt"));
    CHECK(f.open(QIODevice::WriteOnly));
    f.write("1\n00:00:01,000 --> 00:00:02,000\nhi\n");
    f.close();
    r.chat.sendFile(f.fileName());
    CHECK(pump(3000, [&] { return r.kind(-1) == u"file"; }));
    SAME(r.state(-1), QStringLiteral("waiting"));
    r.chat.receiveShare({"share1", "film.srt", "Me", {}, 36, 18, true});
    SAME(r.state(-1), QStringLiteral("moving"));
    r.chat.receiveShare({"share1", "film.srt", "Me", {}, 36, 36, true, true});
    SAME(r.state(-1), QStringLiteral("done"));

    r.chat.sendFile(scratch("not there.srt"));
    CHECK(pump(2000, [] { return !told().toasts.isEmpty(); }));
    CHECK(told().toasts.last().contains("not there.srt"));
    r.wire.someone = false;
    r.chat.sendFile(f.fileName());
    pump(300);
    SAME(r.wire.files.size(), qsizetype(1));

    // Something from a friend: nothing happens until I say yes.
    r.chat.receiveShare({"in1", "..\\evil\u202Egpj.exe", "Sara", {}, 1000, 0});
    SAME(r.state(-1), QStringLiteral("offered"));
    CHECK(!r.get(-1, ChatModel::FileNameRole).toString().contains(QChar(0x202E)));
    SAME(r.chat.unread(), 1);
    CHECK(r.wire.accepted.isEmpty());
    r.chat.acceptFile("in1");
    r.chat.acceptFile("in1");
    SAME(r.wire.accepted, QStringList{"in1"});
    SAME(r.wire.folders, QStringList{""}); // Downloads
    r.chat.receiveShare({"in1", "x", "Sara", {}, 1000, 1000, false, false, true});
    SAME(r.state(-1), QStringLiteral("failed"));
    r.chat.receiveShare({"in2", "b.zip", "Sara", {}, 10, 0});
    r.chat.declineFile("in2");
    SAME(r.state(-1), QStringLiteral("declined"));
    SAME(r.wire.declined, QStringList{"in2"});
    r.chat.receiveShare({"in2", "b.zip", "Sara", {}, 10, 5, false, false, true});
    SAME(r.state(-1), QStringLiteral("declined"));

    // Subtitles go to the film, films open, programs never run.
    r.chat.receiveShare({"in3", "a.srt", "Sara", {}, 36, 0});
    r.chat.acceptFile("in3");
    r.chat.receiveShare({"in3", "a.srt", "Sara", f.fileName(), 36, 36, false, true});
    CHECK(r.get(-1, ChatModel::FileUrlRole).toString().startsWith("file:///"));
    film().has = true;
    r.chat.openFile("in3");
    SAME(film().subtitles, QStringList{f.fileName()});
}

CASE(chat_pictures) {
    Room r;
    r.wire.owners = {{"p1", "a"}, {"p2", "b"}, {"p3", "a"}, {"p4", "a"}};
    r.chat.sendFile(smallPicture());
    CHECK(pump(3000, [&] { return r.kind(-1) == u"image"; }));
    SAME(r.wire.sent.size(), qsizetype(1));
    SAME(r.wire.sent[0].image, QStringLiteral("share1"));
    SAME(r.get(-1, ChatModel::ImageSizeRole).toSize(), QSize(320, 200));
    CHECK(r.get(-1, ChatModel::FileUrlRole).toString().startsWith("file:///"));
    CHECK(!r.wire.files[0].contains("holiday")); // our copy, not their file name

    // One picture from Sara, the message first, then the file.
    const auto pic = ChatPictures::take(smallPicture("b.png"), scratch("incoming"));
    const QString fileName = QFileInfo(pic.path).fileName();
    r.chat.receive({"i1", "a", "Sara", {}, 9, {}, {}, {}, "p1"});
    SAME(r.state(-1), QStringLiteral("waiting"));
    r.chat.receiveShare({"p1", fileName, "Sara", {}, pic.bytes, 0});
    SAME(r.state(-1), QStringLiteral("moving"));
    SAME(r.get(-1, ChatModel::ImageSizeRole).toSize(), QSize(320, 200)); // before it arrives
    CHECK(!r.wire.folders.last().isEmpty());                             // not into Downloads
    r.chat.receiveShare({"p1", fileName, "Sara", pic.path, pic.bytes, pic.bytes, false, true});
    CHECK(pump(3000, [&] { return r.state(-1) == u"done"; }));
    CHECK(r.get(-1, ChatModel::FileUrlRole).toString().contains("/chat/pictures/"));
    SAME(r.chat.rowCount(), 3);

    // The file first, then the message: one row all the same.
    r.chat.receiveShare({"p3", fileName, "Sara", {}, 500, 0});
    r.chat.receive({"i3", "a", "Sara", {}, 9, {}, {}, {}, "p3"});
    SAME(r.chat.rowCount(), 4);
    SAME(r.kind(-1), QStringLiteral("image"));
    SAME(r.state(-1), QStringLiteral("moving"));

    // "Picture" that is Nima's file offer, or huge, or a program: never fetched by itself / never shown.
    r.chat.receive({"i2", "a", "Sara", {}, 9, {}, {}, {}, "p2"});
    r.chat.receiveShare({"p2", "x.png", "Nima", {}, 500, 0});
    SAME(r.state(-1), QStringLiteral("offered"));
    r.chat.receive({"i4", "a", "Sara", {}, 9, {}, {}, {}, "p4"});
    r.chat.receiveShare({"p4", "x.png", "Sara", {}, 900LL * 1024 * 1024, 0});
    SAME(r.state(-1), QStringLiteral("offered"));
    QFile exe(scratch("incoming/x.png"));
    CHECK(exe.open(QIODevice::WriteOnly) && exe.write("MZ this is a program") > 0);
    exe.close();
    r.chat.receiveShare({"p3", fileName, "Sara", exe.fileName(), 500, 500, false, true});
    CHECK(pump(3000, [&] { return r.state(3) == u"failed"; }));
    CHECK(r.get(3, ChatModel::FileUrlRole).toString().isEmpty() && !exe.exists());

    // The setting is respected.
    Settings::instance()->setLoadChatImages(false);
    r.chat.receive({"i5", "a", "Sara", {}, 9, {}, {}, {}, "p5"});
    r.chat.receiveShare({"p5", "x.png", "Sara", {}, 500, 0});
    SAME(r.state(-1), QStringLiteral("offered"));

    // This moment of the film.
    r.wire.frame = QImage(1920, 800, QImage::Format_RGB32);
    r.wire.frame.fill(Qt::black);
    r.wire.film = 3492;
    r.chat.sendMoment();
    CHECK(pump(3000, [&] { return r.wire.sent.size() == 2; }));
    SAME(r.get(-1, ChatModel::FilmTimeRole).toDouble(), 3492.0);
}

// One picture is one line, also when it is read again another day.
CASE(chat_history_lines) {
    ChatRow file, image, text;
    file.kind = ChatRow::File; file.id = "p1"; file.sender = "Sara"; file.fileName = "picture-320x200-ab.png"; file.size = 9; file.state = "offered";
    image = file; image.kind = ChatRow::Image; image.id = "i1"; image.state = "done";
    text.id = "t1"; text.sender = "Me"; text.self = true; text.text = "from a tunnel"; text.state = "waiting";
    file.at = image.at = text.at = QDateTime::currentMSecsSinceEpoch();
    const auto rows = ChatHistory::parse(ChatHistory::line(file) + "{\"d\":\"p1\"}\n" + ChatHistory::line(image) + ChatHistory::line(text));
    SAME(rows.size(), qsizetype(2));
    CHECK(rows[0].kind == ChatRow::Image && rows[0].id == "i1");
    SAME(rows[1].state, QString()); // it went out long ago

    {
        Room r;
        r.wire.owners = {{"p1", "a"}};
        r.chat.openHistory("host:pictures", false);
        pump(500);
        r.chat.receiveShare({"p1", "picture-320x200-ab.png", "Sara", {}, 900, 0});
        SAME(r.kind(-1), QStringLiteral("file"));
        r.chat.receive({"i1", "a", "Sara", {}, 9, {}, {}, {}, "p1"});
        SAME(r.kind(-1), QStringLiteral("image"));
        r.chat.receive({{}, {}, {}, "Old: said by an old app"});
        r.chat.shutdown(3000);
    }
    Room again;
    again.chat.openHistory("host:pictures", false);
    CHECK(pump(3000, [&] { return again.chat.rowCount() == 3; })); // the day, the picture, the words
    SAME(again.kind(1), QStringLiteral("image"));
    again.chat.receive({{}, {}, {}, "Old: something new"});        // no id either, and not a repeat
    SAME(again.chat.rowCount(), 4);
    again.chat.shutdown(3000);
    QDir(dataDir() + "/chat").removeRecursively();
}

CASE(chat_history) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch(), day = 86'400'000;
    {
        ChatHistory h(dataDir() + "/chat");
        bool ready = false;
        h.open("host:sara", false, [&](auto) { ready = true; });
        pump(3000, [&] { return ready; });
        int n = 0;
        for (const qint64 at : {now - 3 * day, now - 3 * day + 60'000, now - 3 * day + 60'000 + 200'000, now - day}) {
            ChatRow r;
            r.id = QStringLiteral("old%1").arg(n++);
            r.sender = "Sara";
            r.at = at;
            r.text = "earlier";
            h.add(r);
        }
        h.flush(3000);
    }
    {
        Room r;
        r.from("a", "Sara", "said before the history came", "new1");
        QSignalSpy added(&r.chat, &ChatModel::messageAdded);
        r.chat.openHistory("host:sara", false);
        CHECK(pump(3000, [&] { return r.chat.rowCount() == 8; })); // 5 messages, 3 days
        QStringList kinds;
        for (int i = 0; i < r.chat.rowCount(); ++i) kinds.append(r.kind(i).left(1));
        SAME(kinds.join(""), QStringLiteral("dtttdtdt"));
        CHECK(!r.get(2, ChatModel::FirstOfGroupRole).toBool()); // a minute later
        CHECK(r.get(3, ChatModel::FirstOfGroupRole).toBool());  // more than three minutes later
        SAME(r.text(4), QStringLiteral("Yesterday"));
        SAME(r.chat.unread(), 1);
        CHECK(added.isEmpty()); // saved messages are not news
        SAME(r.chat.indexOf("new1"), 7);
        SAME(r.chat.firstUnread(), 7); // it moved down with its message
        r.chat.receiveReaction("old3", QString::fromUtf8("❤️"), true, "a", "Sara");
        CHECK(!r.get(5, ChatModel::ReactionsRole).toList().isEmpty());
        r.chat.shutdown(3000);
    }
    {
        Room kim;
        kim.chat.openHistory("host:kim", false);
        kim.from("a", "Kim", "from another room");
        kim.chat.shutdown(3000);
    }
    const auto files = [] { return QDir(dataDir() + "/chat").entryInfoList({"*.jsonl"}, QDir::Files).size(); };
    SAME(files(), qsizetype(2));
    Room again;
    again.chat.openHistory("host:sara", false);
    CHECK(pump(3000, [&] { return again.chat.indexOf("new1") == 7; }));
    CHECK(!again.get(5, ChatModel::ReactionsRole).toList().isEmpty());
    again.chat.clearHistory(); // all of them, though this room is open
    SAME(again.chat.rowCount(), 0);
    CHECK(pump(2000, [&] { return files() == 0; }));
    again.from("a", "Sara", "after that", "new2"); // and this one goes on being kept
    again.chat.shutdown(3000);
    SAME(files(), qsizetype(1));
    Room last;
    last.chat.openHistory("host:sara", false);
    CHECK(pump(2000, [&] { return last.chat.rowCount() == 2; }));
    SAME(last.chat.indexOf("new2"), 1);

    Settings::instance()->setKeepChatHistory(false);
    Room none;
    none.chat.openHistory("host:kim", false);
    none.from("a", "Kim", "secret");
    none.chat.shutdown(3000);
    CHECK(!none.chat.historyOpen());
    for (const auto& f : QDir(dataDir() + "/chat").entryInfoList({"*.jsonl"}, QDir::Files)) {
        QFile file(f.filePath());
        CHECK(file.open(QIODevice::ReadOnly) && !file.readAll().contains("secret"));
    }
}

CASE(chat_ten_thousand) {
    {
        ChatHistory h(dataDir() + "/chat");
        bool ready = false;
        h.open("host:sara", false, [&](auto) { ready = true; });
        pump(3000, [&] { return ready; });
        for (int i = 0; i < 4500; ++i) {
            ChatRow r;
            r.id = QStringLiteral("old%1").arg(i);
            r.sender = i % 7 ? "Sara" : "Nima";
            r.at = QDateTime::currentMSecsSinceEpoch() - 86'400'000 + i * 1000;
            r.text = QStringLiteral("message number %1 at 58:12 https://example.com").arg(i);
            h.add(r);
        }
        h.flush(5000);
    }
    Room r;
    QElapsedTimer t, slowest;
    r.chat.openHistory("host:sara", false);
    qint64 worst = 0; // the longest the window would stand still
    while (r.chat.rowCount() < 4500) {
        slowest.start();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        worst = qMax(worst, slowest.elapsed());
    }
    std::printf("      history of 4500: longest stop %lld ms\n", worst);
    CHECK(worst < 120);
    t.start();
    for (int i = 0; i < 10000; ++i) r.from(i % 3 ? "a" : "b", i % 3 ? "Sara" : "Nima", QStringLiteral("line %1 https://x.org 1:02:03").arg(i));
    const qint64 add = t.restart();
    // What a list does while scrolling: every role of the rows in view.
    const int count = r.chat.rowCount();
    const auto roles = r.chat.roleNames().keys();
    for (int i = 0; i < 1000; ++i)
        for (const int role : roles) r.chat.data(r.chat.index(i * (count / 1000)), role);
    const qint64 read = t.restart();
    for (int i = 0; i < 10000; ++i) r.chat.indexOf(QStringLiteral("old%1").arg(i));
    for (int i = 0; i < 1000; ++i) r.chat.receiveSeen("a", "old5");
    const qint64 find = t.elapsed();
    std::printf("      10000 messages %lld ms, 1000 rows drawn %lld ms, 11000 look-ups %lld ms, %d rows\n", add, read, find, count);
    CHECK(add < 1000 && read < 300 && find < 100);
    CHECK(count <= 12000);
    t.start();
    r.chat.shutdown(5000);
    CHECK(t.elapsed() < 2000);
}
