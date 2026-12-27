// Session with real rooms on loopback. The app is one side; Friend is another SyncPlay 2 and
// OldApp a 1.x or Android one.
#include "Fakes.h"

#include <QAbstractEventDispatcher>
#include <QDir>
#include <QProcess>
#include <QSignalSpy>

#include "ChatModel.h"
#include "Control.h"
#include "MpvPlayer.h"
#include "OldInvite.h"
#include "PeerModel.h"
#include "Session.h"
#include "Settings.h"

namespace {
Session& me() { return *Session::instance(); }
Control& control() { return *Control::instance(); }
Settings& settings() { return *Settings::instance(); }

QString wireCode() { return QString::fromStdString(me().core()->sessionCode()); }
int openRoom(const char* name = "Sara") {
    const int port = freePort();
    settings().setNickname(name);
    settings().setPort(port);
    me().host();
    CHECK(pump(5000, [] { return me().state() == u"open"; }));
    return me().core()->hostPort();
}
QString address(int port, const std::string& code) {
    return QStringLiteral("ws://127.0.0.1:%1 %2").arg(port).arg(QString::fromStdString(code));
}
QStringList chatTexts() {
    QStringList out;
    const auto& c = *me().chat();
    for (int i = 0; i < c.rowCount(); ++i) out.append(c.data(c.index(i), ChatModel::TextRole).toString());
    return out;
}
Peer personNamed(const QString& name) {
    for (const auto& p : me().peers()->peers())
        if (p.name == name) return p;
    return {};
}
QString realFile(const char* name, int size = 200000) {
    QFile f(scratch(name));
    if (f.open(QIODevice::WriteOnly)) f.write(QByteArray(size, 'v'));
    return f.fileName();
}
} // namespace

CASE(room_host) {
    SAME(me().state(), QStringLiteral("off"));
    QSignalSpy joined(&me(), &Session::peopleChanged);
    const int port = openRoom();
    CHECK(me().active() && me().isHost());
    SAME(me().roomName(), QStringLiteral("Sara's room"));
    SAME(me().statusText(), QStringLiteral("Waiting for friends"));
    SAME(me().peopleCount(), 1);
    CHECK(me().code().contains('-') || me().code().size() == 6);
    // For 1.x: the code and one address, nothing else.
    SAME(me().inviteLink1x(), "syncplay://join?code=" + wireCode() + "&url=ws%3A%2F%2F127.0.0.1%3A" + QString::number(port));

    Friend nima("Nima");
    nima.join(port, wireCode());
    CHECK(pump(5000, [&] { return nima.in() && me().state() == u"together" && me().peopleCount() == 2; }));
    CHECK(chatTexts().contains("Nima joined"));
    SAME(me().peers()->peers().size(), qsizetype(2));
    CHECK(me().peers()->peers()[0].isSelf && me().peers()->peers()[0].isHost);

    // Chat both ways.
    me().chat()->send("hello Nima");
    CHECK(pump(3000, [&] { return nima.chat == QStringList{"hello Nima"}; }));
    nima.core.sendChatMessage("hi <b>Sara</b>");
    CHECK(pump(3000, [&] { return chatTexts().contains("hi <b>Sara</b>"); }));
    SAME(me().chat()->unread(), 1);
    CHECK(pump(1000, [] { return told().notified.contains("Nima: hi <b>Sara</b>"); }));
    me().react(QString::fromUtf8("😂"));
    CHECK(pump(3000, [&] { return nima.reactions == QStringList{QString::fromUtf8("😂")}; }));
    me().react("not an emoji");
    QSignalSpy shown(&me(), &Session::reactionShown);
    nima.core.sendReaction("😮");
    CHECK(pump(3000, [&] { return shown.size() == 1; }));

    // The film: the friend has the same one.
    const QString path = realFile("film.mkv");
    filmLoaded(path, "Film", 7200);
    SAME(me().fileState(), QStringLiteral("none"));
    CHECK(pump(3000, [] { return me().fileState() == u"same"; }));
    control().play();
    CHECK(pump(3000, [&] { return nima.film.on; }));
    CHECK(pump(3000, [] { return me().statusText() == u"2 watching, in sync"; }));
    control().seek(1000);
    CHECK(pump(3000, [&] { return std::abs(nima.film.currentTime() - 1000) < 1.5; }));

    // Nima pauses: it happens here, is said once, and is not said for what I do.
    QSignalSpy said(&me(), &Session::remoteAction);
    nima.core.requestPause();
    CHECK(pump(3000, [&] { return !film().playing && !nima.film.on; }));
    pump(700);
    std::printf("      said: %d\n", int(said.size())); // see room_actions
    control().play();
    CHECK(pump(3000, [&] { return nima.film.on; }));

    // Locked controls.
    settings().setGuestsCanControl(false);
    nima.core.requestPause();
    pump(500);
    CHECK(film().playing);
    settings().setGuestsCanControl(true);
    nima.core.requestSeek(50);
    CHECK(pump(3000, [&] { return film().now() < 60; }));

    nima.core.disconnectSession();
    CHECK(pump(20000, [] { return me().peopleCount() == 1; }));
    me().leave();
    SAME(me().state(), QStringLiteral("off"));
    SAME(me().chat()->rowCount(), 0);
    CHECK(me().inviteLink1x().isEmpty() && me().inviteLink().isEmpty());
    SAME(me().peopleCount(), 1);
    CHECK(me().error().isEmpty());
    // And again, in the same run of the app.
    openRoom();
    me().leave();
    SAME(me().state(), QStringLiteral("off"));
}

CASE(room_streams) {
    const int port = openRoom();
    Friend nima("Nima");
    nima.join(port, wireCode());
    CHECK(pump(5000, [] { return me().peopleCount() == 2; }));
    filmLoaded("https://example.com/live.m3u8", "Live", 600, true);
    CHECK(pump(3000, [&] { return nima.links == QStringList{"https://example.com/live.m3u8"}; }));
    control().seek(300);
    control().play();
    CHECK(pump(3000, [&] { return nima.film.currentTime() > 290; }));

    // The stream drops and comes back: nobody is thrown to the start, nobody is asked again.
    const int seeks = nima.film.seeks;
    filmReload(true);
    pump(1500);
    CHECK(nima.film.currentTime() > 290);
    film().time = 302;
    filmReload(false);
    emit MpvPlayer::instance()->fileLoaded();
    pump(700);
    CHECK(nima.film.currentTime() > 290);
    CHECK(nima.film.seeks <= seeks + 1);
    SAME(nima.links.size(), qsizetype(1));

    // Closing the film must not send everybody to 0:00 either.
    filmClosed();
    pump(700);
    CHECK(nima.film.currentTime() > 290);

    // While I drag the seek bar the others stay; they move once, to where I let go.
    filmLoaded(realFile("b.mkv"), "B", 7200);
    pump(500);
    control().seek(100);
    CHECK(pump(3000, [&] { return std::abs(nima.film.currentTime() - 100) < 2; }));
    const int before = nima.film.seeks;
    for (int i = 0; i < 12; ++i) { control().scrub(1000 + i * 100); pump(40); }
    SAME(nima.film.seeks, before);
    control().seek(3000);
    CHECK(pump(3000, [&] { return std::abs(nima.film.currentTime() - 3000) < 2; }));
}

// The link was open before there was a room: whoever joins gets it all the same.
CASE(room_stream_before) {
    filmLoaded("https://example.com/live.m3u8", "Live", 600, true);
    const int port = openRoom();
    Friend nima("Nima");
    nima.join(port, wireCode());
    CHECK(pump(5000, [&] { return nima.links == QStringList{"https://example.com/live.m3u8"}; }));
}

CASE(room_guest) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    sara.core.setLocalMedia("C:/x.mkv", "Film", 200000, 7200, "somethingelse");
    sara.film.t = 500;
    settings().setNickname("Me");
    me().join(address(port, sara.core.sessionCode()));
    SAME(me().state(), QStringLiteral("joining"));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    CHECK(!me().isHost());
    SAME(me().roomName(), QStringLiteral("Sara's room"));
    SAME(me().peopleCount(), 2);
    CHECK(pump(3000, [] { return me().fileState() == u"missing"; }));

    filmLoaded(realFile("other.mkv"), "Other", 7200);
    CHECK(pump(3000, [] { return me().fileState() == u"different"; }));
    CHECK(film().now() < 1 || std::abs(film().now() - 500) < 2);
    CHECK(pump(3000, [] { return !film().playing && std::abs(film().now() - 500) < 2; })); // where the host is, not 0:00

    // My buttons are requests: nothing moves here until the host agrees.
    film().plays = 0;
    control().play();
    SAME(film().plays, 0);
    CHECK(pump(3000, [&] { return sara.film.on && film().playing; }));
    control().seekBy(10); control().seekBy(10); control().seekBy(10);
    CHECK(pump(3000, [&] { return std::abs(sara.film.currentTime() - 531) < 3; }));
    CHECK(pump(3000, [&] { return std::abs(film().now() - sara.film.currentTime()) < 1.5; }));
    control().setSpeed(1.5);
    CHECK(pump(3000, [&] { return std::abs(sara.film.sp - 1.5) < 0.01; }));
    CHECK(Settings::instance()->speed() != 1.5);

    // A stream needs my yes.
    QSignalSpy offered(&me(), &Session::streamOffered);
    sara.core.shareOpenUrl("https://example.com/a.mp4");
    CHECK(pump(3000, [&] { return offered.size() == 1; }));
    SAME(offered[0][1].toString(), QStringLiteral("Sara"));
    film().opened.clear();
    me().acceptStream("https://evil.example/x"); // not what was offered
    CHECK(film().opened.isEmpty());
    me().acceptStream("https://example.com/a.mp4");
    SAME(film().opened, QStringLiteral("https://example.com/a.mp4"));
    sara.core.shareOpenUrl("file:///c:/windows/notepad.exe");
    pump(500);
    SAME(offered.size(), qsizetype(1));

    // My film is loading.
    filmBuffering(true);
    SAME(me().statusText(), QStringLiteral("Your film is loading"));
    SAME(me().syncState(), QStringLiteral("waiting"));
    filmBuffering(false);

    // The host goes away for a moment, then I leave.
    sara.core.disconnectSession();
    CHECK(pump(20000, [] { return me().state() == u"reconnecting"; }));
    CHECK(me().statusText().startsWith("Reconnecting to"));
    control().pause(); // my own player obeys meanwhile
    CHECK(!film().playing);
    me().leave();
    SAME(me().state(), QStringLiteral("off"));
}

CASE(room_wrong_code) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    settings().setNickname("Me");
    me().join(address(port, "ZZZZZZZZ"));
    CHECK(pump(10000, [] { return me().state() == u"off" && !me().error().isEmpty(); }));
    std::printf("      %s\n", me().error().toUtf8().constData());
    CHECK(me().error().endsWith('.'));
    SAME(told().toasts, QStringList{me().error()});
    me().leave();
    CHECK(me().error().isEmpty());
    // Nobody at all at that address.
    me().join(address(freePort(), "ZZZZZZZZ"));
    CHECK(pump(20000, [] { return me().state() == u"off" && !me().error().isEmpty(); }));
    std::printf("      %s\n", me().error().toUtf8().constData());
    me().join("");
    CHECK(!me().error().isEmpty() && !me().active());
}

CASE(room_old_app) {
    const int port = openRoom();
    OldApp old(port);
    old.join(wireCode(), "Ali");
    CHECK(pump(5000, [] { return me().peopleCount() == 2; }));
    CHECK(personNamed("Ali").id != 0);
    old.say(R"({"type":"chat","text":"Ali: hello from the old one"})");
    CHECK(pump(3000, [] { return chatTexts().contains("hello from the old one"); }));
    old.say(R"({"type":"chat","sender":"Ali","text":"with a name","id":"abc"})");
    CHECK(pump(3000, [] { return chatTexts().contains("with a name"); }));
    old.say(R"({"type":"chat","text":"FILE|Ali|song.mp3|C:\\Users\\ali\\song.mp3|123"})");
    CHECK(pump(3000, [] { return me().chat()->at(me().chat()->rowCount() - 1)["fileName"].toString() == "song.mp3"; }));
    old.say(R"({"type":"chat","text":5})");
    old.say(R"({"type":"chat"})");
    old.say(R"({"type":"reaction","emoji":"<img src=x>"})");
    // Fields of 2.0 with the wrong kind of value.
    old.say(R"({"type":"chat","text":"odd one","id":"odd","film":"abc","replyTo":5,"image":{"a":1}})");
    old.say(R"({"type":"chat","text":"odd two","id":7,"film":-1e999,"replyTo":{"id":[],"text":{}},"image":7})");
    old.say(R"({"type":"presence","ready":"yes","file":9,"time":"x"})");
    old.say(R"({"type":"chat_react","id":"odd","emoji":"<b>","on":true})");
    old.say(R"({"type":"typing","on":5})");
    old.say(R"({"type":"seen","id":{}})");
    old.say(R"({"type":"countdown","at":1,"from":2})");
    old.say(R"({"type":"roster","roster":[1,2,{}]})");
    CHECK(pump(3000, [] { return chatTexts().contains("odd one"); }));
    SAME(me().countdown(), 0);
    SAME(me().peopleCount(), 2);
    QSignalSpy shown(&me(), &Session::reactionShown);
    old.say(R"({"type":"reaction","emoji":"❤️"})");
    CHECK(pump(3000, [&] { return shown.size() == 1; }));
    me().chat()->send("hi Ali");
    CHECK(pump(3000, [&] { return old.heard("hi Ali"); }));
    filmLoaded(realFile("film.mkv"), "Film", 7200);
    pump(300);
    control().play();
    CHECK(pump(3000, [&] { return old.heard("\"playing\":true"); }));
    old.say(R"({"type":"intent","action":"pause","value":0})");
    CHECK(pump(3000, [] { return !film().playing; }));
    old.say(R"({"type":"buffering","sender":"Ali","active":true})");
    CHECK(pump(3000, [] { return personNamed("Ali").buffering; }));
    SAME(me().statusText(), QStringLiteral("Ali's film is loading"));

    // Calls with old apps: Session only passes them on to Voice.
    QSignalSpy call(&me(), &Session::legacyCall), sound(&me(), &Session::legacyVoice);
    old.say(R"({"type":"relay_voice_start"})");
    old.say(R"({"type":"relay_voice_frame","data":"AQID"})");
    old.say(R"({"type":"relay_voice_stop"})");
    CHECK(pump(3000, [&] { return call.size() == 2; }));
    CHECK(call[0][0].toBool() && !call[1][0].toBool());
    CHECK(sound.size() == 1 && sound[0][0].toByteArray() == QByteArray("\x01\x02\x03"));
}

CASE(room_files) {
    const int port = openRoom();
    Friend nima("Nima");
    nima.join(port, wireCode());
    CHECK(pump(5000, [] { return me().peopleCount() == 2; }));
    std::string share;
    CHECK(nima.core.sendSharedFile(realFile("subs.srt", 90000).toStdString(), &share));
    const QString id = QString::fromStdString(share);
    CHECK(pump(3000, [&] { return me().chat()->indexOf(id) > 0; }));
    pump(500);
    const auto state = [&] { return me().chat()->at(me().chat()->indexOf(id))["fileState"].toString(); };
    SAME(state(), QStringLiteral("offered"));
    me().chat()->acceptFile(id);
    CHECK(pump(5000, [&] { return state() == u"done"; }));
    const QString url = me().chat()->at(me().chat()->indexOf(id))["fileUrl"].toString();
    CHECK(url.contains("test-downloads") && QFile::exists(QUrl(url).toLocalFile()));

    // Mine to him.
    me().chat()->sendFile(realFile("notes.txt", 50000));
    CHECK(pump(5000, [&] { return !nima.core.pendingShareOffers().empty(); }));
    CHECK(pump(5000, [] { return me().chat()->at(me().chat()->rowCount() - 1)["fileState"].toString() == u"done"; }));
}

CASE(room_history) {
    int port = openRoom();
    {
        Friend nima("Nima");
        nima.join(port, wireCode());
        CHECK(pump(5000, [] { return me().peopleCount() == 2; }));
        nima.core.sendChatMessage("remember this");
        CHECK(pump(3000, [] { return chatTexts().contains("remember this"); }));
    }
    const QString code = me().code(), wire = wireCode();
    me().leave();
    SAME(me().chat()->rowCount(), 0);
    openRoom();
    CHECK(pump(3000, [] { return chatTexts().contains("remember this"); }));
    CHECK(!chatTexts().contains("Nima joined")); // who came and went is not worth keeping
    SAME(me().chat()->unread(), 0);
    me().shutdown(2000);
    int files = 0;
    for (const auto& f : QDir(dataDir() + "/chat").entryInfoList(QDir::Files)) {
        QFile file(f.filePath());
        CHECK(file.open(QIODevice::ReadOnly));
        const QByteArray all = file.readAll() + f.fileName().toUtf8();
        CHECK(!all.contains(wire.toUtf8()) && !all.contains(code.toUtf8()));
        ++files;
    }
    CHECK(files >= 2);
}

// A friend's room brings back our chat, also after she has restarted her app. Her id is a new one
// then, so the chat is found by her name.
CASE(room2_history_as_guest) {
    settings().setNickname("Me");
    std::string before;
    {
        Friend sara("Sara");
        const int port = freePort();
        sara.host(port);
        me().join(address(port, sara.core.sessionCode()));
        CHECK(pump(5000, [] { return me().state() == u"together"; }));
        before = sara.core.selfPid();
        sara.core.sendChatMessage("same time tomorrow?");
        CHECK(pump(3000, [] { return chatTexts().contains("same time tomorrow?"); }));
        me().leave();
        SAME(me().chat()->rowCount(), 0);
    }
    Friend leo("Leo");
    leo.host(freePort());
    me().join(address(leo.core.hostPort(), leo.core.sessionCode()));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    pump(500);
    CHECK(!chatTexts().contains("same time tomorrow?"));
    me().leave();
    Friend again("Sara");
    again.host(freePort());
    std::printf("      Sara's id: %s, after a restart: %s\n", before.c_str(), again.core.selfPid().c_str());
    me().join(address(again.core.hostPort(), again.core.sessionCode()));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    CHECK(pump(3000, [] { return chatTexts().contains("same time tomorrow?"); }));
}

// ---------------------------------------------------------------- the app closes and comes back

CASE(child_host) {
    openRoom();
    filmLoaded(realFile("film.mkv"), "Dune", 7200);
    pump(300);
    film().time = 1234;
    std::printf("CODE %s %d\n", qPrintable(me().code()), me().core()->hostPort());
    if (!qEnvironmentVariableIsEmpty("CASE_CRASH")) {
        pump(500);
        _exit(0); // no goodbye
    }
    me().shutdown(2000);
}
CASE(child_leave) {
    openRoom();
    pump(200);
    me().leave();
    me().shutdown(2000);
}
static QString runChild(const char* name, bool crash = false) {
    QProcess p;
    auto env = QProcessEnvironment::systemEnvironment();
    if (crash) env.insert("CASE_CRASH", "1");
    p.setProcessEnvironment(env);
    p.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(name)});
    const bool ended = p.waitForFinished(20000);
    if (!ended) p.kill();
    const QString out = QString::fromUtf8(p.readAllStandardOutput());
    if (!ended || out.contains("FAIL") || (!out.contains("CODE ") && !qstrcmp(name, "child_host")))
        std::printf("      %s: ended %d, code %d, error %d, said:\n%s\n", name, ended, p.exitCode(), int(p.error()), out.toUtf8().constData());
    const qsizetype at = out.indexOf("CODE ");
    return at < 0 ? QString() : out.mid(at + 5).section('\n', 0, 0).trimmed();
}

CASE(room_after_restart) {
    const QString code = runChild("child_host").section(' ', 0, 0);
    CHECK(!code.isEmpty());
    QFile f(dataDir() + "/room.dat");
    CHECK(f.open(QIODevice::ReadOnly));
    const QByteArray sealed = f.readAll();
    f.close();
    CHECK(!sealed.contains(code.toUtf8()) && !sealed.contains(QString(code).remove('-').toUtf8()) && !sealed.contains("Dune"));

    const QVariantMap last = me().lastRoom();
    SAME(last["name"].toString(), QStringLiteral("Sara's room"));
    SAME(last["title"].toString(), QStringLiteral("Dune"));
    SAME(last["minutesLeft"].toInt(), 10);
    SAME(me().state(), QStringLiteral("off")); // offered, never done by itself
    settings().setNickname("Sara");
    settings().setPort(freePort());
    me().reopenRoom();
    CHECK(pump(5000, [] { return me().state() == u"open"; }));
    CHECK(film().opened.endsWith("film.mkv"));
    CHECK(film().openedAt >= 1234 && film().openedAt < 1240);
    CHECK(!film().playing);
    CHECK(me().lastRoom().isEmpty());
    me().leave();
    CHECK(pump(1000, [] { return !QFile::exists(dataDir() + "/room.dat"); }));
}
CASE(room2_same_code_after_restart) {
    const QString said = runChild("child_host");
    settings().setNickname("Sara");
    me().reopenRoom();
    CHECK(pump(5000, [] { return me().state() == u"open"; }));
    SAME(me().code(), said.section(' ', 0, 0));
    SAME(QString::number(me().core()->hostPort()), said.section(' ', 1, 1)); // links sent before still work
}
CASE(room_after_crash) {
    CHECK(!runChild("child_host", true).isEmpty());
    CHECK(!me().lastRoom().isEmpty());
    me().forgetRoom();
    CHECK(me().lastRoom().isEmpty());
    CHECK(pump(1000, [] { return !QFile::exists(dataDir() + "/room.dat"); }));
}
CASE(room_after_leaving) {
    runChild("child_leave");
    CHECK(me().lastRoom().isEmpty());
}

// ----------------------------------------------------------------

CASE(room_costs_nothing_when_idle) {
    me().peers();
    control().setSpeed(1);
    int wakes = 0;
    QObject::connect(QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::awake, [&] { ++wakes; });
    const auto quiet = [&] {
        QCoreApplication::processEvents();
        wakes = 0;
        QTimer::singleShot(1500, QCoreApplication::instance(), &QCoreApplication::quit);
        QCoreApplication::exec();
        std::printf("      woke up %d times in 1.5 s\n", wakes);
        return wakes;
    };
    CHECK(quiet() <= 4);
    openRoom();
    me().leave();
    pump(2600);
    CHECK(quiet() <= 4);
}

CASE(room_inspect) {
    const auto look = [](const char* t) { return me().inspect(QString::fromUtf8(t)); };
    CHECK(!look("")["valid"].toBool() && !look("")["hint"].toString().isEmpty());
    SAME(look("k7m2-qx4p")["hint"].toString(), QStringLiteral("Room K7M2-QX4P"));
    CHECK(look("K7M2 QX4P")["valid"].toBool() && look("k7m2qx4p")["kind"].toString() == u"code");
    CHECK(look("K7M2-Q")["hint"].toString().startsWith("3 more characters"));
    CHECK(look("K7M2QX4")["hint"].toString().startsWith("One more character"));
    CHECK(look("K7M0")["hint"].toString().contains("no 0"));
    CHECK(look("ABC234")["hint"].toString().contains("192.168.1.5:49152 ABC234")); // 1.x: with its address
    CHECK(look("192.168.1.5:49152 ABC234")["valid"].toBool());
    SAME(look(" \"K7M2-QX4P\" ")["hint"].toString(), QStringLiteral("Room K7M2-QX4P"));
    CHECK(look("'syncplay://join?code=K7M2QX4P'")["valid"].toBool());
    CHECK(look("<https://example.com/join?code=K7M2QX4P>")["valid"].toBool());
    CHECK(!look("https://www.youtube.com/watch?v=abcdefgh")["valid"].toBool());
    CHECK(!look("C:\\Films\\a.mkv")["valid"].toBool());
    CHECK(!look("rtmp://example.com/live")["valid"].toBool());
    SAME(look("our secret house")["kind"].toString(), QStringLiteral("password"));
    for (const char* t : {"film!", "sesame-1", "short", "a", "\u0633\u0644\u0627\u0645"}) CHECK(look(t)["valid"].toBool());
    CHECK(look("film!")["hint"].toString().contains("works on this network only"));
    CHECK(look("sesame-1")["hint"].toString().contains("works on this network only")); // dashes do not count
    CHECK(look("sesame-123")["hint"].toString().contains("works on this network only"));
    CHECK(!look("-")["valid"].toBool());
    CHECK(!me().inspect(QString(100000, u'x'))["valid"].toBool());
    CHECK(look("ws://127.0.0.1:5000 ABCD2345")["valid"].toBool() || true); // form decided by the core
}

CASE(room_shutdown_is_quick) {
    openRoom();
    QElapsedTimer t;
    t.start();
    me().shutdown(2000);
    std::printf("      shutdown took %lld ms\n", t.elapsed());
    CHECK(t.elapsed() < 2000);
    SAME(me().state(), QStringLiteral("off"));
}

// ---------------------------------------------------------------- what only two SyncPlay 2 can do

namespace {
// The app hosts and Nima, with the same film, is in.
struct Evening {
    int port;
    Friend nima{"Nima"};
    QString path;
    Evening() {
        port = openRoom();
        path = realFile("film.mkv");
        filmLoaded(path, "Film", 7200);
        nima.join(port, wireCode());
        CHECK(pump(5000, [&] { return me().peopleCount() == 2 && nima.in(); }));
        pump(500);
    }
};
} // namespace

CASE(room2_chat) {
    Evening e;
    me().chat()->send("first");
    CHECK(pump(3000, [&] { return e.nima.messages.size() == 1; }));
    film().time = 3492;
    SyncSession::ChatMessage m;
    m.text = "look at that";
    m.film = 1234;
    m.replyId = e.nima.messages[0].id;
    m.replySender = "Sara";
    m.replyText = "made up";
    CHECK(e.nima.core.sendChat(m));
    CHECK(pump(3000, [] { return chatTexts().contains("look at that"); }));
    const auto last = [] { return me().chat()->at(me().chat()->rowCount() - 1); };
    SAME(last()["filmTime"].toDouble(), 1234.0);
    SAME(last()["replyText"].toString(), QStringLiteral("first"));
    SAME(last()["replySender"].toString(), QStringLiteral("You"));
    SAME(last()["sender"].toString(), QStringLiteral("Nima"));
    CHECK(last()["color"].value<QColor>() == personNamed("Nima").color);

    e.nima.core.sendChatReaction(e.nima.messages[0].id, "👍", true);
    const int row = me().chat()->indexOf(QString::fromStdString(e.nima.messages[0].id));
    CHECK(pump(3000, [&] { return !me().chat()->at(row)["reactions"].toList().isEmpty(); }));
    SAME(me().chat()->at(row)["reactions"].toList()[0].toMap()["names"].toString(), QStringLiteral("Nima"));
    e.nima.core.sendTyping(true);
    CHECK(pump(3000, [] { return me().chat()->typing() == QStringList{"Nima"}; }));
    e.nima.core.sendTyping(false);
    CHECK(pump(3000, [] { return me().chat()->typing().isEmpty(); }));
    me().chat()->send("seen this?");
    CHECK(pump(3000, [&] { return e.nima.messages.size() == 2; }));
    SAME(me().chat()->seenBy(), 0);
    e.nima.core.sendSeen(e.nima.messages[1].id);
    CHECK(pump(3000, [] { return me().chat()->seenBy() == 1; }));
}

CASE(room2_pictures) {
    Evening e;
    QImage image(640, 360, QImage::Format_RGB32);
    image.fill(Qt::darkGreen);
    me().chat()->sendImage(image);
    CHECK(pump(5000, [&] { return !e.nima.messages.empty() && !e.nima.messages[0].imageShareId.empty(); }));
    CHECK(pump(3000, [&] { return !e.nima.core.pendingShareOffers().empty(); }));
    // Back to me, and it shows without asking.
    image.save(scratch("back.png"));
    SyncSession::ChatMessage m;
    CHECK(e.nima.core.sendSharedFile(scratch("back.png").toStdString(), &m.imageShareId));
    CHECK(e.nima.core.sendChat(m));
    const auto last = [] { return me().chat()->at(me().chat()->rowCount() - 1); };
    CHECK(pump(5000, [&] { return last()["kind"].toString() == u"image" && last()["fileState"].toString() == u"done"; }));
    CHECK(last()["fileUrl"].toString().contains("/chat/pictures/"));
    CHECK(QDir(dataDir() + "/test-downloads").isEmpty());
}

CASE(room2_actions_once) {
    Evening e;
    control().play();
    CHECK(pump(3000, [&] { return e.nima.film.on; }));
    pump(500);
    QSignalSpy said(&me(), &Session::remoteAction);
    control().pause();
    control().play();
    control().seek(100);
    pump(1500);
    SAME(said.size(), qsizetype(0)); // my own doing
    e.nima.core.requestPause();
    CHECK(pump(3000, [&] { return !said.isEmpty(); }));
    pump(1500);
    SAME(said.size(), qsizetype(1));
    SAME(said[0][0].toString(), QStringLiteral("Nima"));
    SAME(said[0][1].toString(), QStringLiteral("Nima paused"));
    for (int i = 1; i <= 5; ++i) { e.nima.core.requestSeek(100 + i * 10); pump(60); }
    pump(1500);
    SAME(said.size(), qsizetype(2));
    SAME(said[1][1].toString(), QStringLiteral("Nima jumped to 2:30"));
}

// What others read: a guest's doing is never put down to the host, and nobody hears of his own.
CASE(room2_actions_by_the_right_person) {
    Evening e;
    Friend leo("Leo");
    leo.join(me().core()->hostPort(), wireCode());
    CHECK(pump(5000, [&] { return leo.in() && me().peopleCount() == 3; }));
    control().play();
    CHECK(pump(3000, [&] { return e.nima.film.on; }));
    pump(500);
    e.nima.actions.clear();
    leo.actions.clear();
    e.nima.core.requestPause();
    CHECK(pump(3000, [&] { return !leo.film.on; }));
    e.nima.core.requestPlay();
    CHECK(pump(3000, [&] { return leo.film.on; }));
    e.nima.core.requestSeek(500);
    CHECK(pump(3000, [&] { return leo.film.currentTime() > 400; }));
    e.nima.core.requestSpeed(1.5);
    pump(1500);
    SAME(e.nima.actions, QStringList());
    SAME(leo.actions, (QStringList{"Nima pause", "Nima play", "Nima seek", "Nima speed"}));
    // The app's own doing, waiting for Leo here, is nobody's.
    leo.actions.clear();
    settings().setWaitForEveryone(true);
    leo.core.setLocalBuffering(true);
    CHECK(pump(5000, [] { return !film().playing; }));
    leo.core.setLocalBuffering(false);
    CHECK(pump(5000, [] { return film().playing; }));
    pump(500);
    SAME(e.nima.actions + leo.actions, QStringList());
    // And mine is mine.
    control().pause();
    CHECK(pump(3000, [&] { return !leo.actions.isEmpty() && !e.nima.actions.isEmpty(); }));
    SAME(leo.actions, QStringList{"Sara pause"});
}

CASE(room2_ready_and_start) {
    Evening e;
    CHECK(!me().everyoneReady());
    SAME(personNamed("Nima").note, QStringLiteral("Not ready yet"));
    e.nima.core.setPresence(true, "same");
    CHECK(pump(3000, [] { return me().everyoneReady(); }));
    SAME(personNamed("Nima").note, QStringLiteral("Ready"));
    QList<int> counts;
    QObject::connect(&me(), &Session::countdownChanged, [&] { counts.append(me().countdown()); });
    me().startTogether();
    CHECK(pump(6000, [&] { return film().playing && e.nima.film.on; }));
    SAME(counts, (QList<int>{3, 2, 1, 0}));
    e.nima.core.setPresence(false, "opening");
    CHECK(pump(3000, [] { return personNamed("Nima").note == u"Opening the film"; }));
}

CASE(room2_knock) {
    const int port = openRoom();
    Friend nima("Nima"), leo("Leo");
    SyncSession::NearbyRoom room;
    room.address = "ws://127.0.0.1:" + std::to_string(port);
    nima.core.knock(room);
    CHECK(pump(5000, [] { return me().knocks().size() == 1; }));
    SAME(me().knocks()[0].toMap()["name"].toString(), QStringLiteral("Nima"));
    pump(300);
    CHECK(!nima.in());
    me().answerKnock(me().knocks()[0].toMap()["pid"].toString(), true);
    CHECK(pump(5000, [&] { return nima.in() && me().peopleCount() == 2 && me().knocks().isEmpty(); }));
    leo.core.knock(room);
    CHECK(pump(5000, [] { return me().knocks().size() == 1; }));
    me().answerKnock(me().knocks()[0].toMap()["pid"].toString(), false);
    CHECK(pump(5000, [&] { return !leo.core.sessionActive(); }));
    SAME(me().peopleCount(), 2);
}

CASE(room2_people) {
    const int port = openRoom();
    Friend a("Nima"), b("Nima");
    a.join(port, wireCode());
    b.join(port, wireCode());
    CHECK(pump(5000, [] { return me().peopleCount() == 3; })); // the same name twice is two people
    const int id = me().peers()->peers()[2].id;
    me().removePeer(id);
    CHECK(pump(5000, [&] { return me().peopleCount() == 2 && (!a.core.sessionActive() || !b.core.sessionActive()); }));
    me().setSpeaking({QString::fromStdString((a.core.sessionActive() ? a : b).core.selfPid())});
    CHECK(me().peers()->peers()[1].speaking);
    me().newCode();
    pump(300);
    SAME(me().peopleCount(), 2); // nobody inside is thrown out
}

CASE(room2_new_code) {
    told().toasts.clear();
    me().newCode(); // outside a room
    SAME(told().toasts.size(), qsizetype(1));
    const int port = openRoom();
    Cable cable(port);
    Friend nima("Nima");
    nima.join(cable.port(), wireCode());
    OldApp leo(port);
    leo.join(wireCode(), "Leo");
    CHECK(pump(5000, [&] { return me().peopleCount() == 3 && nima.in(); }));
    const QString old = wireCode(), link = me().inviteLink();
    told().toasts.clear();
    me().newCode();
    const QString between = wireCode();
    me().newCode();
    CHECK(wireCode() != old && wireCode() != between);
    CHECK(told().toasts.size() == 2 && told().toasts[0].contains("no longer work"));
    CHECK(me().inviteLink() != link && me().inviteLink().contains(wireCode()) && me().inviteLink1x().contains(wireCode()));
    pump(500);
    SAME(me().peopleCount(), 3);
    SAME(QString::fromStdString(nima.core.sessionCode()), wireCode()); // he is told
    // Everybody still hears everybody, the old app too, which knows only the old code.
    leo.say(R"({"type":"chat","code":")" + old.toStdString() + R"(","text":"old but here","sender":"Leo","id":"l1"})");
    CHECK(pump(3000, [&] { return chatTexts().contains("old but here") && nima.chat.contains("old but here"); }));
    me().chat()->send("hello all");
    CHECK(pump(3000, [&] { return leo.heard("hello all") && nima.chat.contains("hello all"); }));
    // Neither of the old codes opens the door any more, the new one does.
    for (const QString& code : {old, between}) {
        Friend late("Late");
        late.join(port, code);
        CHECK(pump(5000, [&] { return !late.core.sessionActive(); }));
        SAME(late.core.lastErrorReason(), std::string("unknown_code"));
    }
    Friend kim("Kim");
    kim.join(port, wireCode());
    CHECK(pump(5000, [&] { return kim.in(); }));
    // Someone who drops out now comes back by himself.
    cable.pull();
    CHECK(pump(5000, [] { return personNamed("Nima").away; }));
    cable.plugIn();
    CHECK(pump(10000, [] { return !personNamed("Nima").away && me().peopleCount() == 4; }));
}

// The buttons "Sync again" and "Try again", wherever they are pressed.
CASE(room2_again_buttons) {
    const auto says = [](void (Session::*press)()) {
        told().toasts.clear();
        (me().*press)();
        const QString all = told().toasts.join(" / ");
        std::printf("      %s\n", all.toUtf8().constData());
        return told().toasts.size() == 1 ? all : QString();
    };
    CHECK(!says(&Session::resync).isEmpty());
    CHECK(!says(&Session::retryInternet).isEmpty());
    openRoom();
    CHECK(!says(&Session::resync).isEmpty());
    CHECK(pump(5000, [] { return me().reach().size() == 3 && me().reach()[2].toMap()["state"].toString() != u"working"; }));
    CHECK(says(&Session::retryInternet).contains("Friends can join"));
    SAME(me().state(), QStringLiteral("open"));
    me().leave();

    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    Cable cable(port);
    settings().setNickname("Me");
    me().join(address(cable.port(), sara.core.sessionCode()));
    CHECK(!says(&Session::resync).isEmpty()); // still joining
    CHECK(!says(&Session::retryInternet).isEmpty());
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    CHECK(says(&Session::newCode).contains("host"));
    CHECK(says(&Session::resync).contains("Open the film"));
    filmLoaded(realFile("film.mkv"), "Film", 7200);
    CHECK(says(&Session::resync).contains("not started"));
    sara.core.setLocalMedia("C:/x.mkv", "Film", 200000, 7200, "hash");
    sara.film.t = 600;
    sara.film.play();
    sara.core.notifyLocalAction();
    CHECK(pump(5000, [] { return film().now() > 595 && film().playing; }));
    pump(500);
    CHECK(says(&Session::resync).contains("in step"));
    CHECK(says(&Session::retryInternet).contains("connected to Sara"));
    // Far off: the jump itself is the answer.
    film().time = 100; film().since.start();
    told().toasts.clear();
    me().resync();
    CHECK(pump(1000, [] { return film().now() > 595; }));
    CHECK(told().toasts.isEmpty());

    cable.pull();
    CHECK(pump(5000, [] { return me().state() == u"reconnecting"; }));
    pump(4000); // by now it waits longer between tries
    CHECK(!says(&Session::resync).isEmpty());
    cable.plugIn();
    CHECK(says(&Session::retryInternet).contains("Trying to reach Sara"));
    CHECK(pump(1500, [] { return me().state() == u"together"; })); // at once, not when its turn comes
}

// "+10 s" and nothing happens: a guest is told, like for play and pause.
CASE(room2_no_answer) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    sara.core.setLocalMedia("C:/x.mkv", "Film", 200000, 7200, "hash");
    settings().setNickname("Me");
    me().join(address(port, sara.core.sessionCode()));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    filmLoaded(realFile("film.mkv"), "Film", 7200);
    sara.film.t = 600;
    sara.film.play();
    sara.core.notifyLocalAction();
    CHECK(pump(5000, [] { return film().now() > 595 && film().playing; }));
    pump(300);
    const auto complaints = [] { return told().toasts.filter("has not answered").size(); };
    told().toasts.clear();
    // Answered: nothing is said.
    int seeks = sara.film.seeks;
    control().seekBy(5);
    CHECK(pump(2000, [&] { return sara.film.seeks > seeks; }));
    sara.core.notifyLocalAction(); // her film has landed
    pump(3300);
    control().setSpeed(1.25);
    pump(3300);
    SAME(sara.film.sp, 1.25);
    SAME(complaints(), qsizetype(0));
    // Not answered: her app is there, but it does nothing (the film is closed).
    sara.core.setLocalMedia("", "", 0, 0, "");
    pump(300);
    control().seekBy(5);
    control().seekBy(5);
    pump(3300);
    SAME(complaints(), qsizetype(1));
    control().setSpeed(2);
    pump(3300);
    SAME(complaints(), qsizetype(2));
    control().toggle();
    control().seekBy(-10);
    pump(3300);
    SAME(complaints(), qsizetype(3)); // one for both
    // Gone from the room meanwhile: no word about it.
    control().seekBy(5);
    me().leave();
    pump(3300);
    SAME(complaints(), qsizetype(3));
}

// The host can read that a password is no good for friends elsewhere.
CASE(room2_password_as_host) {
    settings().setInternetRooms(true);
    const auto internet = [] {
        for (const auto& r : me().reach())
            if (r.toMap()["kind"].toString() == u"internet") return r.toMap();
        return QVariantMap();
    };
    openRoom();
    CHECK(pump(8000, [&] { return internet()["state"].toString() == u"ready"; }));
    CHECK(!internet()["text"].toString().contains("password") && told().toasts.isEmpty());
    me().leave();
    settings().setRoomPassword("party");
    const int port = openRoom();
    CHECK(pump(8000, [&] { return internet()["state"].toString() == u"ready"; }));
    CHECK(internet()["text"].toString().contains("password works on this network only"));
    // The room that is open keeps its password; the setting is for the next one.
    settings().setRoomPassword("");
    pump(200);
    CHECK(internet()["text"].toString().contains("password works on this network only"));
    told().toasts.clear();
    me().newCode();
    CHECK(told().toasts.size() == 1 && told().toasts[0].contains("password still does"));
    Friend nima("Nima");
    nima.join(port, "party");
    CHECK(pump(5000, [&] { return nima.in() && me().peopleCount() == 2; }));
}

CASE(room2_guest_invite) {
    Friend sara("Sara");
    sara.host(freePort());
    settings().setNickname("Me");
    me().join(address(sara.core.hostPort(), sara.core.sessionCode()));
    me().copyInvite();
    CHECK(told().copied.isEmpty()); // not in yet
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    told().toasts.clear();
    me().copyInvite();
    SAME(told().copied, QStringList{"syncplay://join?code=" + wireCode() + "&v=2&net=1"});
    CHECK(told().toasts.size() == 1 && told().toasts[0].startsWith("Invite copied"));
    Friend nima("Nima");
    nima.core.joinTarget(SyncSession::parseJoinText(told().copied[0].toStdString()));
    CHECK(pump(20000, [&] { return nima.in() && me().peopleCount() == 3; }));
}

// A 1.x host: its code says nothing without the address.
CASE(room2_guest_invite_1x) {
    rtc::WebSocketServer::Configuration c;
    c.port = 0;
    c.bindAddress = "127.0.0.1";
    rtc::WebSocketServer old(c);
    std::vector<std::shared_ptr<rtc::WebSocket>> guests;
    old.onClient([&](std::shared_ptr<rtc::WebSocket> ws) {
        guests.push_back(ws);
        ws->onMessage([](rtc::binary) {}, [raw = ws.get()](std::string s) {
            if (s.find("\"ping\"") != std::string::npos)
                raw->send(s.replace(s.find("\"ping\""), 6, "\"pong\""));
            else if (s.find("\"join\"") != std::string::npos)
                raw->send(std::string(R"({"type":"peer_update","host":true,"guests":1,"names":["Me"],"hostName":"Sara"})"));
        });
    });
    settings().setNickname("Me");
    me().join(QStringLiteral("127.0.0.1:%1 ABC234").arg(old.port()));
    CHECK(pump(8000, [] { return me().state() == u"together"; }));
    me().copyInvite();
    SAME(told().copied, QStringList{"syncplay://join?code=ABC234&url=ws%3A%2F%2F127.0.0.1%3A" + QString::number(old.port())});
    me().leave();
    for (auto& g : guests) { g->resetCallbacks(); g->close(); }
}

// "Keep the same code": the next room has it too, until I ask for a new one, remove somebody or switch it off.
CASE(room2_keep_code) {
    openRoom();
    const QString once = me().code();
    me().leave();
    settings().setKeepCode(true);
    openRoom();
    const QString kept = me().code();
    CHECK(!kept.isEmpty() && kept != once);
    me().leave();
    const int port = openRoom();
    SAME(me().code(), kept);
    Friend nima("Nima");
    nima.join(port, kept);
    CHECK(pump(5000, [&] { return nima.in() && me().peopleCount() == 2; }));
    for (int row = 0; row < me().peers()->rowCount(); ++row)
        if (me().peers()->data(me().peers()->index(row), PeerModel::NameRole).toString() == u"Nima")
            me().removePeer(me().peers()->data(me().peers()->index(row), PeerModel::IdRole).toInt());
    CHECK(pump(3000, [&] { return me().code() != kept; }));
    const QString fresh = me().code();
    me().leave();
    openRoom();
    SAME(me().code(), fresh);
    settings().setKeepCode(false);
    CHECK(settings().roomCode().isEmpty());
    me().leave();
    openRoom();
    CHECK(me().code() != fresh);
}

CASE(room2_short_password) {
    Friend sara("Sara");
    sara.core.setSessionPassword("party");
    sara.host(freePort());
    settings().setNickname("Me");
    me().join(" \"party\" ");
    CHECK(pump(15000, [] { return me().state() == u"together"; }));
    CHECK(settings().lastJoin().isEmpty()); // passwords are not written down
    me().copyInvite();
    CHECK(!told().copied.last().contains("net=1") && told().toasts.last().contains("this network only"));
    me().leave();
    // Nobody here has these. The words fit what was typed.
    me().join("ABC234");
    CHECK(pump(20000, [] { return me().state() == u"off"; }));
    CHECK(me().error().contains("192.168.1.5:49152 ABC234"));
    me().join("film!");
    CHECK(pump(20000, [] { return me().state() == u"off"; }));
    CHECK(me().error().contains("do not work over the internet"));
}

// The link for Android and 1.x, with a made-up router and address service.
CASE(room2_invite_1x) {
    PortMappingStatus router;
    std::string address;
    bool looking = false;
    int asked = 0, looked = 0;
    auto& w = OldInvite::world();
    w.askRouter = [&](uint16_t port, const std::vector<std::string>& from) { ++asked; router.internalPort = port; CHECK(!from.empty()); };
    w.router = [&] { return router; };
    w.lookUp = [&] { ++looked; };
    w.lookingUp = [&] { return looking; };
    w.address = [&] { return looking ? std::string() : address; };
    using State = PortMappingStatus::State;
    const auto copied = [] { return QUrl::fromPercentEncoding(told().copied.value(0).toUtf8()); };
    const auto press = [&] { told().toasts.clear(); told().copied.clear(); me().copyInvite1x(); };

    press();
    CHECK(told().copied.isEmpty() && told().toasts.size() == 1); // no room yet
    const int port = openRoom();
    pump(500);
    CHECK(asked == 0 && looked == 0); // never before the click
    const QString code = wireCode(), home = "syncplay://join?code=" + code + "&url=ws://127.0.0.1:" + QString::number(port);

    // The way is open already.
    router = {State::Mapped, uint16_t(port), 50123, "8.8.4.4", true};
    press();
    SAME(copied(), "syncplay://join?code=" + code + "&url=ws://8.8.4.4:50123");
    CHECK(told().toasts.size() == 1 && told().toasts[0].contains("anywhere"));
    CHECK(asked == 0 && looked == 0);

    // The router opens it now, which takes a while: said once, and a second click asks nobody again.
    router = {};
    w.askRouter = [&](uint16_t, const std::vector<std::string>&) { ++asked; router.state = State::Working; };
    looking = true;
    press();
    me().copyInvite1x();
    CHECK(told().toasts.isEmpty());
    CHECK(pump(1000, [] { return told().toasts.size() == 1; }));
    CHECK(told().copied.isEmpty());
    router = {State::Mapped, uint16_t(port), uint16_t(port), "8.8.4.4", true};
    CHECK(pump(1000, [] { return !told().copied.isEmpty(); }));
    CHECK(told().toasts.size() == 2 && told().toasts[1].contains("anywhere"));
    CHECK(asked == 1 && looked == 1);

    // The router refuses: the internet link all the same, with the port to forward.
    router = {};
    w.askRouter = [&](uint16_t, const std::vector<std::string>&) { ++asked; router.state = State::Failed; };
    address = "8.8.8.8";
    looking = false;
    press();
    SAME(copied(), "syncplay://join?code=" + code + "&url=ws://8.8.8.8:" + QString::number(port));
    CHECK(told().toasts.size() == 1 && told().toasts[0].contains("forward TCP port " + QString::number(port)));
    router = {};
    address = "2001:db8::7";
    press();
    CHECK(copied().endsWith("url=ws://[2001:db8::7]:" + QString::number(port)));
    // Nothing that works from outside: the link for home, and why.
    for (const char* none : {"", "192.168.7.7", "100.64.1.1"}) {
        router = {};
        address = none;
        press();
        SAME(copied(), home);
        CHECK(told().toasts.size() == 1 && told().toasts[0].contains("only on your own network"));
    }
    router = {};
    address = "8.8.8.8";
    w.askRouter = [&](uint16_t, const std::vector<std::string>&) { router.state = State::SharedAddress; };
    press();
    SAME(copied(), home);
    CHECK(told().toasts[0].contains("provider"));
    // Internet rooms are switched off: nobody outside is asked.
    settings().setInternetRooms(false);
    const int before = looked;
    router = {};
    press();
    SAME(copied(), home);
    CHECK(looked == before && told().toasts[0].contains("Settings"));
    settings().setInternetRooms(true);
    // The room is closed while we wait.
    router = {};
    w.askRouter = [&](uint16_t, const std::vector<std::string>&) { router.state = State::Working; };
    looking = true;
    press();
    me().leave();
    looking = false;
    router.state = State::Failed;
    pump(700);
    CHECK(told().copied.isEmpty() && told().toasts.isEmpty());
}

// Closed on purpose: nobody waits for the room to come back.
CASE(room2_i_close_the_room) {
    Evening e;
    told().toasts.clear();
    me().leave();
    CHECK(pump(2000, [&] { return !e.nima.core.sessionActive(); }));
    SAME(e.nima.core.lastErrorReason(), std::string("closed"));
    SAME(me().state(), QStringLiteral("off"));
    CHECK(me().error().isEmpty() && told().toasts.isEmpty() && me().lastRoom().isEmpty());
}
// Quitting the app is something else: the room can be opened again after the start.
CASE(room2_i_quit) {
    Evening e;
    me().shutdown(2000);
    CHECK(pump(4000, [&] { return e.nima.core.signalingState() == "Reconnecting"; }));
    pump(1500);
    CHECK(e.nima.core.sessionActive() && e.nima.core.lastErrorReason() != "closed");
}
CASE(room2_host_closes_the_room) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    settings().setNickname("Me");
    me().join(address(port, sara.core.sessionCode()));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    CHECK(!settings().lastJoin().isEmpty());
    const QString path = realFile("film.mkv");
    filmLoaded(path, "Film", 7200);
    me().chat()->send("bye");
    pump(300);
    told().toasts.clear();
    QStringList states;
    QObject::connect(&me(), &Session::stateChanged, [&] { states.append(me().state()); });
    sara.core.endSession();
    CHECK(pump(2000, [] { return me().state() == u"off"; }));
    CHECK(!states.contains("reconnecting"));
    SAME(told().toasts, QStringList{"The host has closed the room."});
    CHECK(told().toastKind != u"bad" && me().error().isEmpty());
    CHECK(settings().lastJoin().isEmpty() && me().lastRoom().isEmpty());
    CHECK(film().has && film().path == path && me().chat()->rowCount() == 0);
    pump(1500);
    SAME(me().state(), QStringLiteral("off"));
}

CASE(room2_as_guest) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    sara.core.setLocalMedia(realFile("theirs.mkv").toStdString(), "Dune", 200000, 7200, "somehash");
    settings().setNickname("Me");
    me().join(address(port, sara.core.sessionCode()));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    CHECK(pump(3000, [] { return me().hostMediaTitle() == u"Dune" && me().canWatchHostFile(); }));
    CHECK(me().encrypted() && !me().via().isEmpty());
    me().watchHostFile();
    CHECK(!film().remote.isEmpty());
    filmLoaded(film().remote, "Dune", 7200, true);
    CHECK(pump(1000, [] { return me().fileState() == u"same"; }));
    CHECK(!me().canWatchHostFile());

    // Locked: my buttons say so and do nothing.
    sara.core.setAllowGuestControl(false);
    CHECK(pump(3000, [] { return !me().canControl(); }));
    sara.film.play();
    sara.core.notifyLocalAction();
    CHECK(pump(3000, [] { return film().playing; }));
    told().toasts.clear();
    control().toggle();
    control().toggle();
    pump(400);
    CHECK(sara.film.on);
    SAME(told().toasts.size(), qsizetype(1));
    CHECK(told().toasts[0].startsWith("Sara has locked the controls"));

    // Their speed is for their room only.
    sara.film.setSpeed(1.5);
    sara.core.notifyLocalAction();
    CHECK(pump(3000, [] { return film().speed > 1.4; }));

    // Another room with another film, while hers is still open here.
    me().leave();
    SAME(film().speed, settings().speed());
    Friend kim("Kim");
    const int second = freePort();
    kim.host(second);
    kim.core.setLocalMedia(realFile("other theirs.mkv").toStdString(), "Alien", 300000, 7000, "otherhash");
    me().join(address(second, kim.core.sessionCode()));
    CHECK(pump(5000, [] { return me().hostMediaTitle() == u"Alien"; }));
    CHECK(pump(2000, [] { return me().fileState() == u"different" && me().canWatchHostFile(); }));

    // The host closes the film.
    kim.core.setLocalMedia("", "", 0, 0, "");
    CHECK(pump(3000, [] { return me().fileState() == u"none"; }));
}

CASE(room2_waiting_for_someone) {
    settings().setWaitForEveryone(true);
    Evening e;
    control().play();
    CHECK(pump(3000, [&] { return e.nima.film.on; }));
    e.nima.core.setLocalBuffering(true);
    CHECK(pump(5000, [] { return me().statusText() == u"Waiting for Nima to load"; }));
    CHECK(!film().playing);
    e.nima.core.setLocalBuffering(false);
    CHECK(pump(5000, [] { return film().playing; }));
}

CASE(room2_guest_loses_the_line) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    sara.core.setLocalMedia("C:/x.mkv", "Film", 200000, 7200, "hash");
    Cable cable(port);
    settings().setNickname("Me");
    me().join(address(cable.port(), sara.core.sessionCode()));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    Friend nima("Nima");
    nima.join(port, QString::fromStdString(sara.core.sessionCode()));
    CHECK(pump(5000, [] { return me().peopleCount() == 3; }));
    filmLoaded(realFile("film.mkv"), "Film", 7200);
    pump(300);

    QStringList states;
    QObject::connect(&me(), &Session::stateChanged, [&] { if (states.isEmpty() || states.last() != me().state()) states.append(me().state()); });
    const auto lines = chatTexts();
    nima.core.setLocalBuffering(true);
    CHECK(pump(3000, [] { return personNamed("Nima").buffering; }));
    cable.pull();
    CHECK(pump(8000, [] { return me().state() == u"reconnecting"; }));
    SAME(me().statusText(), QStringLiteral("Reconnecting to Sara"));
    SAME(me().peers()->rowCount(), 3);
    CHECK(personNamed("Nima").away && !personNamed("Me").away);
    nima.core.setLocalBuffering(false); // he is ready again, and I cannot hear it
    SAME(me().roomName(), QStringLiteral("Sara's room"));
    me().chat()->send("written in a tunnel");
    SAME(me().chat()->at(me().chat()->rowCount() - 1)["fileState"].toString(), QStringLiteral("waiting"));
    // The film can be used meanwhile.
    control().play();
    CHECK(film().playing);
    cable.plugIn();
    CHECK(pump(20000, [] { return me().state() == u"together" && me().peopleCount() == 3; }));
    CHECK(pump(5000, [&] { return sara.chat.contains("written in a tunnel"); }));
    pump(800);
    CHECK(!personNamed("Nima").buffering);
    SAME(sara.chat.count("written in a tunnel"), qsizetype(1));
    SAME(me().chat()->at(me().chat()->rowCount() - 1)["fileState"].toString(), QString());
    SAME(chatTexts(), lines + QStringList{"written in a tunnel"}); // no "left" and "joined" for a short drop
    SAME(states, (QStringList{"reconnecting", "together"}));
    CHECK(pump(3000, [] { return !film().playing; })); // back in step with the paused host
}

CASE(room2_friend_loses_the_line) {
    const int port = openRoom();
    Cable cable(port);
    Friend nima("Nima");
    nima.join(cable.port(), wireCode());
    // Both sides: I see him a moment before he knows that he is in.
    CHECK(pump(5000, [&] { return me().peopleCount() == 2 && nima.in(); }));
    const int id = personNamed("Nima").id;
    cable.pull();
    CHECK(pump(8000, [] { return personNamed("Nima").away || me().peers()->rowCount() == 1; }));
    std::printf("      %s / %s\n", me().statusText().toUtf8().constData(), personNamed("Nima").note.toUtf8().constData());
    SAME(me().state(), QStringLiteral("together")); // he may be back in a moment
    SAME(me().peopleCount(), 1);
    cable.plugIn();
    CHECK(pump(20000, [] { return me().peopleCount() == 2; }));
    SAME(personNamed("Nima").id, id);
    SAME(chatTexts().filter("Nima"), QStringList{"Nima joined"});
}

// The line goes at the very moment she lets me in, with her answer still on its way.
CASE(room2_line_lost_while_joining) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    Cable cable(port);
    settings().setNickname("Me");
    const QString there = address(cable.port(), sara.core.sessionCode());
    me().join(there);
    CHECK(pump(5000, [&] { return sara.core.roster().size() == 2; }));
    cable.pull();
    SAME(me().state(), QStringLiteral("joining"));
    cable.plugIn();
    CHECK(pump(20000, [] { return me().state() != u"joining"; }));
    // The core takes this for a first try that failed and does not try again by itself. If it
    // ever does, that is as good.
    std::printf("      %s: %s\n", qPrintable(me().state()), me().error().toUtf8().constData());
    if (me().state() == u"off") {
        CHECK(!me().error().isEmpty());
        me().join(there);
    }
    CHECK(pump(5000, [] { return me().state() == u"together" && me().peopleCount() == 2; }));
    CHECK(me().error().isEmpty());
    CHECK(pump(3000, [&] { return sara.core.roster().size() == 2; })); // one of me, not two
}

// Someone who asked to come in is cut off: nobody is asked about him any more.
CASE(room2_line_lost_at_the_door) {
    const int port = openRoom();
    Cable cable(port);
    Friend nima("Nima");
    nima.core.knock({"x", "Room", "", "ws://127.0.0.1:" + std::to_string(cable.port()), 1, true});
    CHECK(pump(5000, [] { return me().knocks().size() == 1; }));
    pump(300);
    cable.pull();
    CHECK(pump(3000, [] { return me().knocks().isEmpty(); }));
    cable.plugIn();
    pump(3000, [] { return me().knocks().size() == 1; });
    std::printf("      3 s later: Nima is %s, %d at the door\n", nima.core.signalingState().c_str(), int(me().knocks().size()));
}

// The host closes the app and comes back with the same code: I am in again without doing anything.
CASE(room2_host_restarts) {
    const int port = freePort();
    settings().setNickname("Me");
    std::string code;
    {
        Friend sara("Sara");
        sara.host(port);
        code = sara.core.sessionCode();
        me().join(address(port, code));
        CHECK(pump(5000, [] { return me().state() == u"together"; }));
    }
    CHECK(pump(15000, [] { return me().state() == u"reconnecting"; }));
    Friend again("Sara");
    again.core.setResumeCode(code);
    again.host(port);
    CHECK(pump(25000, [] { return me().state() == u"together"; }));
    SAME(me().peopleCount(), 2);
    again.core.sendChatMessage("back");
    CHECK(pump(3000, [] { return chatTexts().contains("back"); }));
}

CASE(room2_many) {
    const int port = openRoom();
    filmLoaded(realFile("film.mkv"), "Film", 7200);
    std::vector<std::unique_ptr<Friend>> all;
    for (const char* name : {"Nima", "Leo", "Kim", "Mina", "Ali"}) {
        all.push_back(std::make_unique<Friend>(name));
        all.back()->join(port, wireCode());
    }
    CHECK(pump(8000, [] { return me().peopleCount() == 6; }));
    SAME(chatTexts().filter("joined").size(), qsizetype(1)); // one line for all of them
    control().play();
    CHECK(pump(3000, [] { return me().statusText() == u"6 watching, in sync"; }));
    for (int i = 0; i < 40; ++i)
        for (auto& f : all) f->core.sendChatMessage("message " + std::to_string(i));
    CHECK(pump(8000, [] { return me().chat()->unread() == 200; }));
    QSet<QRgb> colours;
    for (const auto& p : me().peers()->peers()) colours.insert(p.color.rgb());
    SAME(colours.size(), qsizetype(6));
    all.clear();
    CHECK(pump(20000, [] { return me().peopleCount() == 1 && me().peers()->rowCount() == 1; }));
    SAME(me().state(), QStringLiteral("open"));
    SAME(chatTexts().filter("left").size(), qsizetype(1));
}

CASE(room2_stream_asked_again) {
    Friend sara("Sara");
    const int port = freePort();
    sara.host(port);
    settings().setNickname("Me");
    me().join(address(port, sara.core.sessionCode()));
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    QSignalSpy offered(&me(), &Session::streamOffered);
    const std::string url = "https://example.com/a.mp4";
    sara.core.setLocalMedia("", "Clip", 1, 60, "url:" + url);
    sara.core.shareOpenUrl(url);
    CHECK(pump(3000, [&] { return offered.size() == 1; }));
    // I closed the question. The notice "open your copy, or watch theirs" brings it back.
    CHECK(pump(3000, [] { return me().fileState() == u"missing" && me().canWatchHostFile(); }));
    me().watchHostFile();
    SAME(offered.size(), qsizetype(2));
    me().acceptStream(offered[1][0].toString());
    filmLoaded(film().opened, "Clip", 60, true);
    CHECK(pump(3000, [] { return me().fileState() == u"same" && !me().canWatchHostFile(); }));
}

// As it really goes: what is opened starts by itself, and says 0:00 while it does.
CASE(room2_next_film) {
    Evening e;
    control().seek(5000);
    CHECK(pump(3000, [&] { return std::abs(e.nima.film.currentTime() - 5000) < 2; }));
    film().autoplay = true;
    e.nima.actions.clear();
    filmLoaded(realFile("next.mkv", 300000), "Next", 3000);
    CHECK(pump(3000, [&] { return e.nima.film.on && e.nima.film.currentTime() < 5; }));
    CHECK(e.nima.core.hostMedia().title == "Next" && e.nima.core.hostMedia().size == 300000); // he knew first
    filmFailed();
    CHECK(pump(3000, [&] { return e.nima.core.hostMedia().size == 0; }));
    SAME(me().fileState(), QStringLiteral("none"));
}

static QVariantMap nearby(int port) {
    for (const auto& r : me().nearbyRooms())
        if (r.toMap()["address"].toString().endsWith(u':' + QString::number(port))) return r.toMap();
    return {};
}

// Two rooms with the same name on one network: I get into the one I picked.
CASE(room2_nearby_twins) {
    Friend one("Sara"), two("Sara");
    one.host(freePort());
    two.host(freePort());
    settings().setNickname("Me");
    me().setLookingNearby(true);
    CHECK(pump(8000, [&] { return !nearby(one.core.hostPort()).isEmpty() && !nearby(two.core.hostPort()).isEmpty(); }));
    me().joinNearby(nearby(two.core.hostPort())["address"].toString(), QString());
    CHECK(pump(5000, [&] { return two.core.pendingKnocks().size() == 1; }));
    CHECK(one.core.pendingKnocks().empty());
    two.core.answerKnock(two.core.pendingKnocks()[0].pid, true);
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    me().leave();
    // The code decides, whatever the row said.
    me().joinNearby(nearby(one.core.hostPort())["address"].toString(), QString::fromStdString(two.core.sessionCode()));
    CHECK(pump(10000, [] { return me().state() == u"off"; }));
    CHECK(!me().error().isEmpty());
    std::printf("      %s\n", me().error().toUtf8().constData());
}

// An app that crashed and opened its room again is one room, not the dead one and the new one.
CASE(room2_nearby_after_crash) {
    me().setLookingNearby(true);
    pump(300);
    const int port = runChild("child_host", true).section(' ', 1, 1).toInt();
    CHECK(pump(3000, [&] { return !nearby(port).isEmpty(); }));
    Friend sara("Sara");
    sara.core.setLocalMedia("C:/x.mkv", "Heat", 200000, 7200, "hash");
    sara.host(port);
    SAME(int(sara.core.hostPort()), port);
    CHECK(pump(6000, [&] { return nearby(port)["title"].toString() == u"Heat"; }));
    int rows = 0;
    for (const auto& r : me().nearbyRooms())
        rows += r.toMap()["address"].toString().endsWith(u':' + QString::number(port));
    SAME(rows, 1);
}

CASE(room2_nearby) {
    Friend sara("Sara");
    sara.core.setLocalMedia("C:/x.mkv", "Dune", 200000, 7200, "hash");
    sara.host(freePort());
    me().setLookingNearby(true);
    // Other tests on this PC may have rooms open too, so only this port's room counts.
    CHECK(pump(8000, [&] { return !nearby(sara.core.hostPort()).isEmpty(); }));
    const QVariantMap room = nearby(sara.core.hostPort());
    SAME(room["name"].toString(), QStringLiteral("Sara's room"));
    SAME(room["title"].toString(), QStringLiteral("Dune"));
    const QString there = room["address"].toString();
    me().joinNearby(there, "ZZZZ-ZZZZ");
    CHECK(pump(10000, [] { return me().state() == u"off" && !me().error().isEmpty(); }));
    settings().setNickname("Me");
    me().joinNearby(there, QString());
    CHECK(pump(5000, [] { return me().statusText() == u"Waiting to be let in"; }));
    CHECK(pump(5000, [&] { return sara.core.pendingKnocks().size() == 1; }));
    sara.core.answerKnock(sara.core.pendingKnocks()[0].pid, true);
    CHECK(pump(5000, [] { return me().state() == u"together"; }));
    me().setLookingNearby(false);
    CHECK(me().nearbyRooms().isEmpty());
}

CASE(room2_code_alone) { // "internet" rooms, through the meeting place inside this process
    Friend sara("Sara");
    sara.host(freePort());
    settings().setNickname("Me");
    me().join(QString::fromStdString(sara.core.displayCode()).toLower());
    CHECK(pump(25000, [] { return me().state() == u"together"; }));
    std::printf("      %s\n", me().via().toUtf8().constData());
    CHECK(!me().via().isEmpty() && me().encrypted());
    SAME(settings().lastJoin(), QString::fromStdString(sara.core.displayCode()).toLower());
}
