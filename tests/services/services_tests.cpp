// Settings, single instance, library, links, updates, subtitles search and crash dumps.
// No window, no sound, only 127.0.0.1. Parts that need a fresh process start this program again
// with a "--child-…" argument.
#include <QtTest>

#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQuickWindow>
#include <QTcpServer>
#include <QTcpSocket>
#include <windows.h>

#include "run_tests.h"

#include "App.h"
#include "Control.h"
#include "CrashDump.h"
#include "FileDialogs.h"
#include "FilmDelays.h"
#include "Http.h"
#include "Library.h"
#include "LibraryStore.h"
#include "Links.h"
#include "MpvPlayer.h"
#include "Secrets.h"
#include "Settings.h"
#include "ShellTools.h"
#include "SingleInstance.h"
#include "SubtitleRules.h"
#include "SubtitleSearch.h"
#include "Updater.h"
#include "WindowMath.h"
#include "YtDlp.h"

using Env = QMap<QString, QString>;

static void writeFile(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly), qPrintable(path));
    f.write(data);
}
static QByteArray readFile(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

static std::unique_ptr<QProcess> startChild(const QStringList& args, const Env& env) {
    auto p = std::make_unique<QProcess>();
    QProcessEnvironment e = QProcessEnvironment::systemEnvironment();
    for (auto it = env.begin(); it != env.end(); ++it)
        e.insert(it.key(), it.value());
    p->setProcessEnvironment(e);
    p->start(QCoreApplication::applicationFilePath(), args);
    return p;
}

// Runs a child to its end and returns what it printed.
static QByteArray child(const QStringList& args, const Env& env, int* exitCode = nullptr) {
    auto p = startChild(args, env);
    if (!p->waitForFinished(20000))
        p->kill();
    if (exitCode)
        *exitCode = p->exitCode();
    return p->readAllStandardOutput();
}

// A web server with fixed answers.
class FakeServer : public QTcpServer {
public:
    struct Answer {
        int status = 200;
        QByteArray body;
        qint64 promised = -1; // a Content-Length that is not true
    };
    QMap<QString, Answer> answers; // by path without query
    QList<QByteArray> requests;    // whole request texts

    FakeServer() {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket* s = nextPendingConnection();
            auto text = std::make_shared<QByteArray>();
            connect(s, &QTcpSocket::readyRead, this, [this, s, text] {
                *text += s->readAll();
                const qsizetype head = text->indexOf("\r\n\r\n");
                if (head < 0)
                    return;
                static const QRegularExpression length("Content-Length: (\\d+)", QRegularExpression::CaseInsensitiveOption);
                const auto m = length.match(QString::fromLatin1(text->left(head)));
                if (m.hasMatch() && text->size() < head + 4 + m.captured(1).toInt())
                    return;
                requests << *text;
                const QString path = QString::fromLatin1(text->split(' ').value(1)).section('?', 0, 0);
                const Answer a = answers.value(path, {404, "nothing here"});
                s->write("HTTP/1.1 " + QByteArray::number(a.status) + " X\r\nConnection: close\r\nContent-Length: " +
                         QByteArray::number(a.promised < 0 ? a.body.size() : a.promised) + "\r\n\r\n" + a.body);
                s->disconnectFromHost();
            });
            connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        });
    }
    QString url(const QString& path = {}) const { return QStringLiteral("http://127.0.0.1:%1%2").arg(serverPort()).arg(path); }
};

static QByteArray silence(int seconds) { // a sound file; enough for the player to be busy with
    constexpr quint32 rate = 8000;
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setByteOrder(QDataStream::LittleEndian);
    const quint32 size = rate * seconds;
    s.writeRawData("RIFF", 4);
    s << quint32(36 + size);
    s.writeRawData("WAVEfmt ", 8);
    s << quint32(16) << quint16(1) << quint16(1) << rate << rate << quint16(1) << quint16(8);
    s.writeRawData("data", 4);
    s << size;
    return out + QByteArray(size, char(0x80));
}

static QImage noise(int w, int h) { // looks like a film frame to the scoring
    QImage i(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            i.setPixel(x, y, qRgb(x * 255 / w, y * 255 / h, (x / 40 + y / 40) % 2 ? 220 : 40));
    return i;
}

class ServicesTests : public QObject {
    Q_OBJECT
    QTemporaryDir m_tmp;
    QString dir(const QString& name) { const QString d = m_tmp.path() + '/' + name; QDir().mkpath(d); return d; }

    // All settings as a fresh process sees them, after setting `set` there.
    QJsonObject settings(const QString& data, const QJsonObject& set = {}, const QString& v1 = {}) {
        Env env{{"SYNCPLAY_DATA_DIR", data}};
        if (!v1.isEmpty())
            env["SYNCPLAY_V1_DIR"] = v1;
        return QJsonDocument::fromJson(child({"--child-settings", QString::fromUtf8(QJsonDocument(set).toJson(QJsonDocument::Compact))}, env)).object();
    }

private slots:
    // --- Settings ------------------------------------------------------------------------------------
    void settingsRoundTrip() {
        const QString d = dir("round");
        const QJsonObject first = settings(d);
        QCOMPARE(first["volume"].toDouble(), 80.0);
        QCOMPARE(first["seekStep"].toDouble(), 5.0);
        settings(d, {{"nickname", "Sara ❤ سارا"}, {"volume", 55.5}, {"port", 28252}, {"subColor", "#ffffcc00"},
                     {"accent", "#ff336699"}, {"shaders", QJsonArray{"C:/a.glsl", "C:/b.glsl"}}, {"guestsCanControl", false}});
        const QJsonObject again = settings(d);
        QCOMPARE(again["nickname"].toString(), "Sara ❤ سارا");
        QCOMPARE(again["volume"].toDouble(), 55.5);
        QCOMPARE(again["port"].toInt(), 28252);
        QCOMPARE(again["subColor"].toString(), "#ffffcc00");
        QCOMPARE(again["accent"].toString(), "#ff336699");
        QCOMPARE(again["shaders"].toArray().size(), 2);
        QCOMPARE(again["guestsCanControl"].toBool(true), false);
        // Back to the default leaves nothing behind, so a later version may choose a better default.
        settings(d, {{"volume", 80}, {"accent", ""}});
        const QJsonObject file = QJsonDocument::fromJson(readFile(d + "/settings.json")).object();
        QVERIFY(!file.contains("volume"));
        QVERIFY(!file.contains("accent"));
        QVERIFY(file.contains("nickname"));
    }

    void settingsKeepWhatTheyDoNotKnow() {
        const QString d = dir("future");
        writeFile(d + "/settings.json", R"({"version":9,"holograms":{"on":true},"chatMode":"hologram","volume":"loud","port":70000,
            "speed":1e300,"nickname":17,"toneMapping":"brighter","subSize":-4,"seekStep":10})");
        const QJsonObject s = settings(d, {{"subSize", 40}});
        QCOMPARE(s["chatMode"].toString(), "side"); // unknown choice: the default
        QCOMPARE(s["volume"].toDouble(), 80.0);     // wrong type: the default
        QCOMPARE(s["port"].toInt(), 65535);
        QCOMPARE(s["speed"].toDouble(), 4.0);
        QCOMPARE(s["nickname"].toString(), Settings::defaultNickname());
        QCOMPARE(s["toneMapping"].toString(), "auto");
        QCOMPARE(s["seekStep"].toDouble(), 10.0);
        const QJsonObject file = QJsonDocument::fromJson(readFile(d + "/settings.json")).object();
        QCOMPARE(file["version"].toInt(), 9);
        QVERIFY(file["holograms"].toObject()["on"].toBool());
        QCOMPARE(file["chatMode"].toString(), "hologram"); // untouched for the version that knows it
        QCOMPARE(file["subSize"].toDouble(), 40.0);
    }

    void settingsRangesOnSet() {
        const QJsonObject s = settings(dir("ranges"), {{"volume", 900}, {"subAlignX", -3}, {"openSubsLanguages", " EN, fa,,<x>,en "},
                                                       {"repeatMode", "sometimes"}, {"nickname", QString(80, QChar(0x633))}});
        QCOMPARE(s["volume"].toDouble(), 130.0);
        QCOMPARE(s["subAlignX"].toInt(), 0);
        QCOMPARE(s["openSubsLanguages"].toString(), "en,fa");
        QCOMPARE(s["repeatMode"].toString(), "off");
        QCOMPARE(s["nickname"].toString(), QString(32, QChar(0x633))); // 64 bytes, whole letters
    }

    void settingsToneMapping() {
        for (const char* curve : {"auto", "clip", "linear", "gamma", "reinhard", "hable", "mobius", "bt.2390", "spline", "bt.2446a", "st2094-40", "st2094-10"}) {
            Settings::instance()->setToneMapping(QString::fromLatin1(curve));
            QCOMPARE(Settings::instance()->toneMapping(), curve);
        }
        Settings::instance()->setTargetPeak(2000);
        QCOMPARE(Settings::instance()->targetPeak(), 2000.0);
        Settings::instance()->resetPicture();
        QCOMPARE(Settings::instance()->toneMapping(), "auto");
    }

    void nicknames() {
        QCOMPARE(Settings::firstName("Amir Salar Saberi", "amirs"), "Amir");
        QCOMPARE(Settings::firstName("  سارا  محمدی ", "x"), "سارا");
        QCOMPARE(Settings::firstName("Saberi, Amir S.", "x"), "Amir");
        QCOMPARE(Settings::firstName("", " amirs "), "amirs");
        QCOMPARE(Settings::firstName(" , ", "amirs"), "amirs");
        const QString standard = Settings::defaultNickname();
        QVERIFY(!standard.isEmpty() && !standard.contains(' '));
        const QString d = dir("names");
        QCOMPARE(settings(d)["nickname"].toString(), standard);
        QCOMPARE(settings(d, {{"nickname", "Sara M"}})["nickname"].toString(), "Sara M");
        QCOMPARE(settings(d)["nickname"].toString(), "Sara M");
        QCOMPARE(settings(d, {{"nickname", "  "}})["nickname"].toString(), standard); // cleared: the default again
        QVERIFY(!readFile(d + "/settings.json").contains("nickname"));
    }

    void settingsSurviveDamage() {
        const QString d = dir("damage");
        settings(d, {{"nickname", "Nima"}});
        settings(d); // a good start makes the backup
        QVERIFY(QFile::exists(d + "/settings.backup.json"));
        for (const QByteArray& broken : {QByteArray(), QByteArray("{\"nickname\": \"Ni"), QByteArray(5000, '\0'), QByteArray("[]")}) {
            writeFile(d + "/settings.json", broken);
            QCOMPARE(settings(d)["nickname"].toString(), "Nima");
            QVERIFY(QFile::exists(d + "/settings.damaged.json"));
        }
        writeFile(d + "/settings.json", "x");
        QFile::remove(d + "/settings.backup.json");
        QCOMPARE(settings(d, {{"volume", 20}})["volume"].toDouble(), 20.0); // and still saves
        QCOMPARE(settings(d)["volume"].toDouble(), 20.0);
    }

    void settingsTwoWindows() {
        const QString d = dir("two");
        writeFile(d + "/settings.json", R"({"version":2,"nickname":"Sara"})");
        // Another window changes the file while this one runs; both changes must stay.
        const QByteArray out = child({"--child-settings", R"({"volume":33})", "--meanwhile", R"({"version":2,"nickname":"Sara","seekStep":12})"},
                                     {{"SYNCPLAY_DATA_DIR", d}});
        QVERIFY(!out.isEmpty());
        const QJsonObject file = QJsonDocument::fromJson(readFile(d + "/settings.json")).object();
        QCOMPARE(file["volume"].toDouble(), 33.0);
        QCOMPARE(file["seekStep"].toDouble(), 12.0);
    }

    // Another program holds the file for a while: nothing is lost, and nothing old comes back.
    void settingsFailedWrite() {
        Settings* s = Settings::instance();
        const QString file = Settings::dataDir() + "/settings.json";
        const auto onDisk = [&](const char* key) { return QJsonDocument::fromJson(readFile(file)).object().value(QLatin1String(key)); };
        writeFile(file, R"({"version":2,"fromTheFuture":1})");
        const auto hold = [&] {
            return CreateFileW(reinterpret_cast<const wchar_t*>(file.utf16()), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        };
        HANDLE h = hold();
        QVERIFY(h != INVALID_HANDLE_VALUE);
        s->setSeekStep(21);
        s->setChatWidth(500);
        QTest::qWait(1600); // the worker has tried
        s->setSeekStep(22); // newer than what failed
        CloseHandle(h);
        QTRY_COMPARE_WITH_TIMEOUT(onDisk("seekStep").toDouble(), 22.0, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(onDisk("chatWidth").toDouble(), 500.0, 9000); // by itself
        QCOMPARE(onDisk("seekStep").toDouble(), 22.0);
        QCOMPARE(onDisk("fromTheFuture").toInt(), 1);
        // The app closes before the next try.
        h = hold();
        QVERIFY(h != INVALID_HANDLE_VALUE);
        s->setChatWidth(384); // the default: leaves the file
        s->setSeekStep(23);
        QTest::qWait(1600);
        s->save(); // still held
        CloseHandle(h);
        QCOMPARE(onDisk("seekStep").toDouble(), 22.0);
        s->save();
        QCOMPARE(onDisk("seekStep").toDouble(), 23.0);
        QVERIFY(onDisk("chatWidth").isUndefined());
        QCOMPARE(onDisk("fromTheFuture").toInt(), 1);
        s->setSeekStep(5);
        s->save();
    }

    void secretsAreNotReadable() {
        const QString d = dir("secret");
        settings(d, {{"roomPassword", "Blue-Whale-7"}, {"openSubsApiKey", "k3y"}});
        const QByteArray file = readFile(d + "/settings.json");
        QVERIFY(!file.contains("Blue-Whale-7") && !file.contains("k3y") && file.contains("dpapi:"));
        QCOMPARE(settings(d)["roomPassword"].toString(), "Blue-Whale-7");
        QCOMPARE(Secrets::unprotect("dpapi:AAAA"), QString());
        QCOMPARE(Secrets::unprotect("plain"), QString());
    }

    void importFromV1() {
        const QString d = dir("import"), v1 = dir("v1 دایر");
        const QByteArray config = readFile(SYNCPLAY_TEST_DIR "/v1_config.json"); // what 1.3.2 writes
        QVERIFY(!config.isEmpty());
        writeFile(v1 + "/config.json", config);
        const QDateTime stamp = QFileInfo(v1 + "/config.json").lastModified();
        const QJsonObject s = settings(d, {}, v1);
        QCOMPARE(s["nickname"].toString(), "Amir");
        QCOMPARE(s["volume"].toDouble(), 64.0);
        QCOMPARE(s["speed"].toDouble(), 1.5);
        QCOMPARE(s["accent"].toString(), "#ffe63366");
        QCOMPARE(s["accentFromVideo"].toBool(true), false);
        QCOMPARE(s["toneMapping"].toString(), "bt.2390");
        QCOMPARE(s["toneMappingParam"].toDouble(), 0.3);
        QCOMPARE(s["roomPassword"].toString(), "pw");
        QCOMPARE(s["port"].toInt(), 49152);
        QCOMPARE(s["guestsCanControl"].toBool(true), false);
        QCOMPARE(s["useSystemProxy"].toBool(), true);
        QCOMPARE(s["subSize"].toDouble(), 44.0);
        QCOMPARE(s["subColor"].toString(), "#ffffcc00");
        QCOMPARE(s["subBold"].toBool(), true);
        QCOMPARE(s["openSubsApiKey"].toString(), "abc");
        QCOMPARE(s["openSubsLanguages"].toString(), "fa,en");
        QCOMPARE(s["importedFromV1"].toBool(), true);
        // These did nothing in 1.x, so they must not suddenly change the picture.
        QCOMPARE(s["brightness"].toDouble(), 0.0);
        QCOMPARE(s["saturation"].toDouble(), 0.0);
        QCOMPARE(s["targetPeak"].toDouble(), 0.0);
        QCOMPARE(s["shaders"].toArray().size(), 0);
        QCOMPARE(s["subOpacity"].toDouble(), 1.0);
        QCOMPARE(s["subMarginX"].toDouble(), 0.0);
        QCOMPARE(s["subAlignX"].toInt(), 1);
        // The library.
        const QJsonArray films = s["library"].toArray();
        QCOMPARE(films.size(), 2);
        QCOMPARE(films[0].toObject()["path"].toString(), "https://example.com/a/clip.mp4?x=1");
        QCOMPARE(films[1].toObject()["title"].toString(), "Night");
        QCOMPARE(films[1].toObject()["leftText"].toString(), "1 hour 10 minutes left");
        // Only once, and 1.x's folder is as it was.
        writeFile(v1 + "/config.json", R"({"nickname":"Other"})");
        QCOMPARE(settings(d, {}, v1)["nickname"].toString(), "Amir");
        writeFile(v1 + "/config.json", config);
        QCOMPARE(QDir(v1).entryList(QDir::Files), QStringList("config.json"));
        QVERIFY(stamp.isValid());
        // An old file without these: the film's colour as 1.x had it, and nothing that nobody chose.
        writeFile(dir("v1c") + "/config.json", R"({"volume":50,"accentColor":[0.4000000059604645,0.5799999833106995,0.9800000190734863],"videoToneMapping":99})");
        const QJsonObject old = settings(dir("import4"), {}, dir("v1c"));
        QCOMPARE(old["accentFromVideo"].toBool(), true);
        QCOMPARE(old["accent"].toString(), "");
        QCOMPARE(old["toneMapping"].toString(), "auto");
        QCOMPARE(old["nickname"].toString(), Settings::defaultNickname());
        // A damaged 1.x file is simply no import.
        writeFile(dir("v1b") + "/config.json", "{ nope");
        QCOMPARE(settings(dir("import2"), {}, dir("v1b"))["volume"].toDouble(), 80.0);
        // Without SYNCPLAY_V1_DIR a test never looks at the owner's 1.x.
        const QJsonObject none = settings(dir("import3"));
        QCOMPARE(none["importedFromV1"].toBool(), false);
        QCOMPARE(none["accentFromVideo"].toBool(true), false); // 2.0's own default
    }

    // --- Links ---------------------------------------------------------------------------------------
    void invites_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("ok");
        QTest::addColumn<QString>("code");
        QTest::addColumn<QString>("where");
        const auto row = [](const char* name, const QString& t, const QString& code = {}, const QString& where = {}) {
            QTest::newRow(name) << t << !code.isEmpty() << code << where;
        };
        row("1.x", "syncplay://join?code=ABC234&url=ws%3A%2F%2F192.168.1.5%3A49152", "ABC234", "192.168.1.5:49152");
        row("other order, slashes", "syncplay://join/?url=wss%3A%2F%2Fhost.example%2Froom&code=ABC234/", "ABC234", "host.example");
        row("ipv6", "syncplay://join?url=ws%3A%2F%2F%5B2001%3Adb8%3A%3A1%5D%3A49152&code=ABC234", "ABC234", "[2001:db8::1]:49152");
        row("code only", "syncplay://join?code=K7M2-QX4P", "K7M2-QX4P", "");
        row("user name in address is not shown", "syncplay://join?code=A&url=ws%3A%2F%2Ftrusted.com%40evil.example%3A1", "A", "evil.example:1");
        row("no code", "syncplay://join?url=ws%3A%2F%2Fa");
        row("bad server scheme", "syncplay://join?code=A&url=file%3A%2F%2F%2FC%3A%2Fx");
        row("javascript", "syncplay://join?code=A&url=javascript%3Aalert(1)");
        row("line break", "syncplay://join?code=A&url=ws%3A%2F%2Fa%0D%0Ab");
        row("other host", "syncplay://leave?code=A");
        row("other scheme", "https://join?code=A");
        row("long code", "syncplay://join?code=" + QString(65, 'A'));
        row("long server", "syncplay://join?code=A&url=ws%3A%2F%2F" + QString(2100, 'a'));
        row("empty", "");
    }
    void invites() {
        QFETCH(QString, text);
        QFETCH(bool, ok);
        QFETCH(QString, code);
        QFETCH(QString, where);
        const auto i = Links::parseInvite(text);
        QCOMPARE(i.has_value(), ok);
        if (i) {
            QCOMPARE(i->code, code);
            QCOMPARE(i->where, where);
            QCOMPARE(i->link, text);
        }
    }

    void linkRules() {
        QVERIFY(Links::isWebLink("https://example.com/x?y"));
        for (const char* bad : {"file:///C:/x.exe", "javascript:alert(1)", "https://", "ms-settings:x", "\\\\server\\x", "http://a\nb", "x"})
            QVERIFY2(!Links::isWebLink(bad), bad);
        QVERIFY(Links::isStreamUrl("RTSP://cam/1") && Links::isStreamUrl("https://a/b.m3u8"));
        QVERIFY(!Links::isStreamUrl("syncplay://join") && !Links::isStreamUrl("C:/a.mp4") && !Links::isStreamUrl("edl://x"));
        QCOMPARE(Links::withoutSecrets("https://me:p%40ss@h.example:8/a@b?c=d@e"), "https://h.example:8/a@b?c=d@e");
        QCOMPARE(Links::withoutSecrets("https://h.example/a@b"), "https://h.example/a@b");
        QCOMPARE(Links::withoutSecrets("https://h.example?u=a@b"), "https://h.example?u=a@b");
        QVERIFY(Links::isSafeToOpen("a.MP4") && Links::isSafeToOpen("b.pdf") && Links::isSafeToOpen("c.jpg"));
        for (const char* bad : {"a.exe", "a.jpg.lnk", "a.hta", "a.url", "a", "a.bat", "a.docm", "a.html", "a.svg", "a.iso"})
            QVERIFY2(!Links::isSafeToOpen(bad), bad);
    }

    void foldersPlayInOrder() {
        const QString d = dir("series");
        for (const char* f : {"Episode 10.mkv", "Episode 2.mkv", "episode 1.MKV", "notes.txt", "Episode 2.srt", "Extras/Bonus.mp4", "all.m3u"})
            writeFile(d + '/' + f, "x");
        QStringList names;
        for (const QString& p : Links::mediaIn(d))
            names << QFileInfo(p).fileName();
        QCOMPARE(names, QStringList({"episode 1.MKV", "Episode 2.mkv", "Episode 10.mkv", "Bonus.mp4"}));
    }

    // --- One running copy ------------------------------------------------------------------------------
    void handOver() {
        const QString name = "-test-" + QUuid::createUuid().toString(QUuid::Id128);
        const Env env{{"SYNCPLAY_INSTANCE", name}};
        auto first = startChild({"--child-receiver"}, env);
        QVERIFY(first->waitForReadyRead(10000)); // "ready"
        first->readAll();
        // Two launches at once, one with a relative name and an option.
        auto a = startChild({"--child-sender", "--ui=x", "Film ۱.mkv", "syncplay://join?code=A"}, env);
        auto b = startChild({"--child-sender", "D:/B.mkv"}, env);
        QVERIFY(a->waitForFinished(10000) && b->waitForFinished(10000));
        QCOMPARE(a->exitCode(), 0);
        QCOMPARE(b->exitCode(), 0);
        QByteArray got;
        QTRY_VERIFY_WITH_TIMEOUT((got += (first->waitForReadyRead(50), first->readAll())).count('\n') >= 3, 5000);
        const QString text = QString::fromUtf8(got);
        QVERIFY2(text.contains(QDir::toNativeSeparators(QDir::current().absoluteFilePath("Film ۱.mkv"))), got);
        QVERIFY(text.contains("syncplay://join?code=A") && text.contains("D:\\B.mkv") && !text.contains("--ui"));

        // 1.x with a file finds us by its own window class and message.
        const HWND old = FindWindowW((L"SyncPlay" + name.toStdWString()).c_str(), nullptr);
        QVERIFY(old);
        wchar_t path[] = L"E:\\Old.mkv";
        COPYDATASTRUCT data{0x53504C31, sizeof(path), path};
        DWORD_PTR result = 0;
        QVERIFY(SendMessageTimeoutW(old, WM_COPYDATA, 0, LPARAM(&data), SMTO_ABORTIFHUNG, 3000, &result) && result);
        data.dwData = 7; // somebody else's message
        QVERIFY(SendMessageTimeoutW(old, WM_COPYDATA, 0, LPARAM(&data), SMTO_ABORTIFHUNG, 3000, &result) && !result);
        got.clear();
        QTRY_VERIFY_WITH_TIMEOUT((got += (first->waitForReadyRead(50), first->readAll())).contains("Old.mkv"), 5000);

        // Without arguments a second window opens.
        int code = 0;
        child({"--child-sender"}, env, &code);
        QCOMPARE(code, 1);
        first->write("quit\n");
        first->closeWriteChannel();
        QVERIFY(first->waitForFinished(5000));
        child({"--child-sender", "x.mkv"}, env, &code); // nobody there: opens normally
        QCOMPARE(code, 1);
    }

    void handOverToV1() {
        const QString name = "-test-" + QUuid::createUuid().toString(QUuid::Id128);
        const Env env{{"SYNCPLAY_INSTANCE", name}};
        auto v1 = startChild({"--child-v1"}, env);
        QVERIFY(v1->waitForReadyRead(10000));
        v1->readAll();
        int code = 1;
        child({"--child-sender", "D:/New.mkv"}, env, &code);
        QCOMPARE(code, 0);
        QByteArray got;
        QTRY_VERIFY_WITH_TIMEOUT((got += (v1->waitForReadyRead(50), v1->readAll())).contains("New.mkv"), 5000);
        // A 2.x window beside it does not take 1.x's own name.
        auto second = startChild({"--child-receiver"}, env);
        QVERIFY(second->waitForReadyRead(10000));
        int count = 0;
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, (L"SyncPlay" + name.toStdWString()).c_str(), nullptr));)
            ++count;
        QCOMPARE(count, 1);
        for (auto* p : {v1.get(), second.get()}) {
            p->write("quit\n");
            p->closeWriteChannel();
            QVERIFY(p->waitForFinished(5000));
        }
    }

    // --- Library -----------------------------------------------------------------------------------------
    void libraryTexts() {
        const auto left = [](double pos, double dur, bool stream = false) {
            LibraryItem i;
            i.position = pos;
            i.duration = dur;
            i.stream = stream;
            return i.leftText();
        };
        QCOMPARE(left(0, 2820), "47 minutes left");
        QCOMPARE(left(5340, 5400), "1 minute left");
        QCOMPARE(left(0, 4800), "1 hour 20 minutes left");
        QCOMPARE(left(0, 7200), "2 hours left");
        QCOMPARE(left(0, 7260), "2 hours 1 minute left");
        QCOMPARE(left(100, 0, true), "Stream");
        LibraryItem i;
        i.with = {"Sara", "Nima"};
        QCOMPARE(i.withText(), "Sara and Nima");
        i.with = {"A", "B", "C", "D"};
        QCOMPARE(i.withText(), "A, B and 2 others");
        QCOMPARE(LibraryStore::titleOf("D:\\Films\\The.Long.Field.mkv"), "The.Long.Field");
        QCOMPARE(LibraryStore::titleOf("https://a.example/x/My%20Film.mp4?t=1"), "My Film");
        QCOMPARE(LibraryStore::titleOf("https://a.example/"), "a.example");
    }

    void libraryRules() {
        LibraryStore s(dir("lib"));
        QVERIFY(!s.load());
        QVERIFY(!s.opened("syncplay-file://3", "Friend's file", 1)); // cannot be opened again
        QVERIFY(!s.opened("\\\\.\\pipe\\x", "", 1));
        LibraryItem* i = s.opened("D:\\Films\\A.mkv", "", 1000);
        QVERIFY(i && i->title == "A" && !i->worthShowing());
        i->duration = 1000;
        i->position = 500;
        QVERIFY(i->worthShowing());
        QCOMPARE(i->resumeAt(), 500.0);
        QCOMPARE(s.find("d:/films/a.MKV")->resumeAt(), 500.0); // Windows names ignore case
        i->position = 985;
        QVERIFY(i->finished() && !i->worthShowing() && i->resumeAt() < 0);
        i->position = 4;
        QVERIFY(i->resumeAt() < 0);
        i->position = 500;
        s.opened("https://u:p@x.example/v.mp4", "V", 900); // an odd clock must not hide the newest
        QCOMPARE(s.items().first().title, "V");
        QCOMPARE(s.items().first().path, "https://x.example/v.mp4");
        s.opened("D:/Films/A.mkv", "A", 3000);
        QCOMPARE(s.items().size(), 2);
        QCOMPARE(s.items().first().position, 500.0); // opening again keeps the place

        s.remove(s.items().first().key());
        QCOMPARE(s.items().size(), 1);
        QVERIFY(s.undoRemove());
        QCOMPARE(s.items().first().title, "A");
        QVERIFY(!s.undoRemove());
        s.clear();
        QCOMPARE(s.items().size(), 0);
        QVERIFY(s.undoRemove() && s.items().size() == 2);
        for (int n = 0; n < 100; ++n)
            s.opened(QStringLiteral("D:/%1.mkv").arg(n), "", 4000 + n);
        QCOMPARE(s.items().size(), LibraryStore::kMaxItems);
    }

    void libraryFile() {
        const QString d = dir("libfile");
        LibraryStore a(d);
        a.opened("D:/سینما/فیلم.mkv", "فیلم", 1000)->position = 77;
        a.opened("https://me:hidden@x.example/v.mp4", "V", 2000)->with = QStringList{"Sara"};
        QVERIFY(a.snapshot().write());
        QVERIFY(!readFile(d + "/library.json").contains("hidden"));
        LibraryStore b(d);
        QVERIFY(b.load());
        QCOMPARE(b.items().size(), 2);
        QCOMPARE(b.items()[1].position, 77.0);
        QCOMPARE(b.items()[0].with, QStringList("Sara"));
        // Two windows: each keeps what the other added; a removal is not undone by the merge.
        b.opened("D:/new.mkv", "New", 3000);
        QVERIFY(b.snapshot().write());
        a.remove(LibraryStore::keyOf("D:/سینما/فیلم.mkv"));
        QVERIFY(a.snapshot().write());
        LibraryStore c(d);
        c.load();
        QCOMPARE(c.items().size(), 2);
        QCOMPARE(c.items()[0].title, "New");
        // Strange files.
        for (const char* bad : {"", "{", "[]", R"({"items":7})", R"({"items":[7,{"path":3},{"path":"D:/x.mkv","position":"a","duration":-5,"picture":"../../x.jpg"}]})"}) {
            writeFile(d + "/library.json", bad);
            LibraryStore e(d);
            e.load();
            QVERIFY(e.items().size() <= 1);
            if (!e.items().isEmpty())
                QVERIFY(e.items()[0].picture.isEmpty() && e.items()[0].duration == 0);
        }
    }

    void libraryTwoWindows() {
        const QString d = dir("libtwo"), film = "D:/Film.mkv", other = "D:/Other.mkv", gone = "D:/Gone.mkv";
        LibraryStore first(d);
        first.opened(film, "Film", 1000)->position = 100;
        first.opened(other, "Other", 1100)->position = 10;
        first.opened(gone, "Gone", 1200)->position = 10;
        first.find(film)->picture = "a.jpg";
        QVERIFY(first.snapshot().write());
        LibraryStore second(d);
        second.load();
        second.find(film)->picture.clear();
        second.opened(film, "Film", 5000)->position = 2500;
        second.find(other)->position = 5; // not watched since
        QVERIFY(second.snapshot().write());
        first.find(other)->watched = 6000;
        first.find(other)->position = 777;
        first.remove(LibraryStore::keyOf(gone));
        QVERIFY(first.snapshot().write()); // the older window closes last
        LibraryStore c(d);
        c.load();
        QCOMPARE(c.items().size(), 2);
        QCOMPARE(c.find(film)->position, 2500.0);
        QCOMPARE(c.find(film)->picture, "a.jpg");
        QCOMPARE(c.find(other)->position, 777.0);
        QCOMPARE(c.items()[0].path, other); // newest first
        // Watched again in the other window after it was removed here.
        second.opened(gone, "Gone", QDateTime::currentMSecsSinceEpoch() + 1000)->position = 60;
        QVERIFY(second.snapshot().write());
        QVERIFY(first.snapshot().write());
        LibraryStore e(d);
        e.load();
        QVERIFY(e.find(gone) && e.find(gone)->position == 60);
    }

    void delaysTwoWindows() {
        const QString file = Settings::dataDir() + "/film-delays.json";
        QFile::remove(file);
        FilmDelays first, second;
        first.remember("D:/A.mkv", {.1, 0});
        first.remember("D:/B.mkv", {.2, 0});
        QVERIFY(first.writer()());
        QCOMPARE(second.of("D:/A.mkv").audio, .1);
        QTest::qWait(5);
        second.remember("D:/A.mkv", {.5, 2});
        second.remember("D:/B.mkv", {0, 0}); // set back
        second.remember("D:/C.mkv", {0, 3});
        QVERIFY(second.writer()());
        first.remember("D:/D.mkv", {.4, 0});
        const auto old = first.writer();
        QVERIFY(old()); // the older window writes last
        FilmDelays c;
        QCOMPARE(c.of("D:/A.mkv").audio, .5);
        QCOMPARE(c.of("D:/A.mkv").subtitles, 2.0);
        QCOMPARE(c.of("D:/B.mkv").audio, 0.0);
        QCOMPARE(c.of("D:/C.mkv").subtitles, 3.0);
        QCOMPARE(c.of("D:/D.mkv").audio, .4);
        // Writes that overtake each other.
        QTest::qWait(5);
        first.remember("D:/D.mkv", {.6, 0});
        QVERIFY(first.writer()());
        QVERIFY(old());
        FilmDelays e;
        QCOMPARE(e.of("D:/D.mkv").audio, .6);
        // Somebody holds the file: still to be saved.
        const HANDLE h = CreateFileW(reinterpret_cast<const wchar_t*>(file.utf16()), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(h != INVALID_HANDLE_VALUE);
        first.remember("D:/E.mkv", {1, 0});
        QVERIFY(!first.writer()());
        QVERIFY(first.dirty());
        CloseHandle(h);
        QVERIFY(first.writer()());
        QVERIFY(!first.dirty());
        FilmDelays f;
        QCOMPARE(f.of("D:/E.mkv").audio, 1.0);
        QCOMPARE(f.of("D:/A.mkv").audio, .5);
        QFile::remove(file);
    }

    void pictures() {
        QImage black(1920, 1080, QImage::Format_RGB32), white = black, dim = black;
        black.fill(Qt::black);
        white.fill(Qt::white);
        dim.fill(QColor(30, 30, 34));
        const QImage good = noise(1920, 1080);
        QCOMPARE(LibraryStore::score(black), 0.0);
        QCOMPARE(LibraryStore::score(white), 0.0);
        QCOMPARE(LibraryStore::score({}), 0.0);
        QVERIFY(LibraryStore::score(dim) < .12);
        QVERIFY2(LibraryStore::score(good) > .5, qPrintable(QString::number(LibraryStore::score(good))));

        const QString d = dir("pics");
        LibraryStore s(d);
        QStringList names;
        for (int n = 0; n < 5; ++n) {
            const QString path = QStringLiteral("D:/%1.mkv").arg(n);
            LibraryItem* i = s.opened(path, "", 1000 + n);
            i->picture = LibraryStore::savePicture(d, i->key(), good);
            QVERIFY(!i->picture.isEmpty());
            names << i->picture;
        }
        QCOMPARE(QSet<QString>(names.begin(), names.end()).size(), 5);
        QCOMPARE(QImage(d + "/posters/" + names[0]).width(), 640);
        QCOMPARE(QImage(d + "/backdrops/" + names[0]).width(), 1920);
        writeFile(d + "/posters/left-over.jpg", "x");
        for (const char* sub : {"/posters", "/backdrops"}) // pretend they are an hour old
            for (const QFileInfo& f : QDir(d + sub).entryInfoList(QDir::Files)) {
                QFile file(f.filePath());
                QVERIFY(file.open(QIODevice::ReadWrite) && file.setFileTime(QDateTime::currentDateTime().addSecs(-3600), QFileDevice::FileModificationTime));
            }
        QVERIFY(s.snapshot().write());
        QCOMPARE(QDir(d + "/posters").entryList(QDir::Files).size(), 5);
        QCOMPARE(QDir(d + "/backdrops").entryList(QDir::Files).size(), LibraryStore::kBackdrops); // only the newest
        QVERIFY(QFile::exists(d + "/backdrops/" + names[4]) && !QFile::exists(d + "/backdrops/" + names[0]));
    }

    void libraryWatchesThePlayer() {
        const QString film = QStringLiteral(SYNCPLAY_TEST_MEDIA "/film1080.mkv");
        if (!QFile::exists(film))
            QSKIP("no test film");
        Library* lib = Library::instance();
        QCoreApplication::processEvents();
        MpvPlayer* p = MpvPlayer::instance();
        p->open(film, 0);
        if (!QTest::qWaitFor([&] { return p->hasMedia() && p->mediaDuration() > 0; }, 6000))
            QSKIP("the player is not there yet");
        p->seek(40);
        QTRY_VERIFY_WITH_TIMEOUT(p->position() > 39, 6000);
        p->pause(); // pausing notes the place at once
        QTRY_VERIFY_WITH_TIMEOUT(lib->resumePosition(film) > 39, 6000);
        QTRY_COMPARE(lib->rowCount(), 1);
        QVERIFY(lib->latest()["leftText"].toString().contains("left"));
        // Another sound track, picked in the (pretend) dialog.
        QByteArray wav("RIFF\x24\x77\x01\x00WAVEfmt \x10\0\0\0\x01\0\x01\0\x80\xbb\0\0\0\x77\x01\0\x02\0\x10\0data\0\x77\x01\0", 44);
        wav += QByteArray(96000, '\0');
        const QString sound = dir("sound") + "/dub.wav";
        writeFile(sound, wav);
        const qsizetype tracks = p->audioTracks().size();
        qputenv("SYNCPLAY_TEST_PICK", sound.toUtf8());
        App::instance()->pickAudio();
        qunsetenv("SYNCPLAY_TEST_PICK");
        QTRY_COMPARE_WITH_TIMEOUT(p->audioTracks().size(), tracks + 1, 6000);
        p->closeMedia();
        lib->flush();
        QVERIFY(lib->resumePosition(film) > 39);
        QVERIFY(readFile(Settings::dataDir() + "/library.json").contains("film1080.mkv"));
        QSignalSpy removed(lib, &QAbstractItemModel::rowsRemoved);
        lib->remove(0);
        QCOMPARE(removed.count(), 1);
        QVERIFY(lib->latest().isEmpty());
        lib->undoRemove();
        QCOMPARE(lib->rowCount(), 1);
    }

    // --- Opening things ------------------------------------------------------------------------------------
    QString sound(const QString& folder, int seconds) { // one film per folder, so nothing follows by itself
        const QString path = dir(folder) + '/' + folder + ".wav";
        writeFile(path, silence(seconds));
        return QDir::toNativeSeparators(path);
    }
    static void pickMore(const QString& path) {
        qputenv("SYNCPLAY_TEST_PICK", path.toUtf8());
        App::instance()->pickMedia(true);
        qunsetenv("SYNCPLAY_TEST_PICK");
    }
    static bool plays(const QString& path) {
        MpvPlayer* p = MpvPlayer::instance();
        return QTest::qWaitFor([&] { return p->path() == path && !p->loading() && p->mediaDuration() > 0; }, 8000);
    }

    void addingAlwaysAdds() {
        MpvPlayer* p = MpvPlayer::instance();
        const QString shortOne = sound("short", 1), more = sound("more", 60), third = sound("third", 60);
        p->closeMedia();
        pickMore(shortOne); // nothing there: it starts
        QVERIFY(plays(shortOne));
        QTRY_VERIFY_WITH_TIMEOUT(p->ended(), 6000);
        pickMore(more);
        QTRY_COMPARE_WITH_TIMEOUT(p->playlist().size(), 2, 3000);
        QCOMPARE(p->path(), shortOne);
        QVERIFY(p->ended());
        // A file opened in Explorer after the end is meant to play.
        App::instance()->openArguments({third});
        QVERIFY(plays(third));
        QCOMPARE(p->playlist().size(), 1);
        App::instance()->openArguments({more}); // and waits its turn while one plays
        QTRY_COMPARE_WITH_TIMEOUT(p->playlist().size(), 2, 3000);
        QCOMPARE(p->path(), third);
        p->closeMedia();
    }

    void subtitlesFindTheirFilm() {
        MpvPlayer* p = MpvPlayer::instance();
        App* app = App::instance();
        const QString good = sound("good", 60), next = sound("next", 60), bad = dir("bad") + "/bad.mkv", subs = dir("subs") + "/words.srt";
        writeFile(bad, "this is no film");
        writeFile(subs, "1\n00:00:01,000 --> 00:00:50,000\nHello\n");
        const auto drop = [&](const QStringList& files) {
            QList<QUrl> urls;
            for (const QString& f : files)
                urls << QUrl::fromLocalFile(f);
            app->dropped(urls, false);
        };
        p->closeMedia();
        QSignalSpy failed(p, &MpvPlayer::failed);
        drop({bad, subs});
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 8000);
        drop({good});
        QVERIFY(plays(good));
        QTest::qWait(400);
        QCOMPARE(p->subtitleTracks().size(), 0);
        // Also when the broken film is the first of a list, which goes on by itself.
        failed.clear();
        drop({bad, good, subs});
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 8000);
        QVERIFY(plays(good));
        QTest::qWait(400);
        QCOMPARE(p->subtitleTracks().size(), 0);
        // The normal case.
        drop({good, subs});
        QTRY_COMPARE_WITH_TIMEOUT(p->subtitleTracks().size(), 1, 8000);
        // Queued behind the film that plays: they come with their own film.
        p->closeMedia();
        drop({good});
        QVERIFY(plays(good));
        app->openArguments({next, subs});
        QTRY_COMPARE_WITH_TIMEOUT(p->playlist().size(), 2, 3000);
        QCOMPARE(p->subtitleTracks().size(), 0);
        p->next();
        QVERIFY(plays(next));
        QTRY_COMPARE_WITH_TIMEOUT(p->subtitleTracks().size(), 1, 8000);
        p->closeMedia();
    }

    void slowDrive() {
        MpvPlayer* p = MpvPlayer::instance();
        const QString asleep = sound("asleep", 60), quick = sound("quick", 60);
        p->closeMedia();
        const auto slowly = [&](auto&& what) {
            qputenv("SYNCPLAY_TEST_SLOW_OPEN", "1200");
            what();
            qunsetenv("SYNCPLAY_TEST_SLOW_OPEN");
        };
        slowly([&] { App::instance()->dropped({QUrl::fromLocalFile(asleep)}, false); });
        App::instance()->dropped({QUrl::fromLocalFile(quick)}, false);
        QVERIFY(plays(quick));
        QTest::qWait(1500);
        QCOMPARE(p->path(), quick);
        // The same with one started from Home, which does not come through App.
        slowly([&] { App::instance()->dropped({QUrl::fromLocalFile(asleep)}, false); });
        Control::instance()->open(quick);
        QTest::qWait(1500);
        QCOMPARE(p->path(), quick);
        // Something added later is no reason to forget the film that was asked for.
        slowly([&] { App::instance()->dropped({QUrl::fromLocalFile(asleep)}, false); });
        pickMore(asleep);
        QTRY_COMPARE_WITH_TIMEOUT(p->path(), asleep, 4000);
        // And what is added late is still added.
        slowly([&] { pickMore(quick); });
        QTRY_COMPARE_WITH_TIMEOUT(p->playlist().size(), 2, 4000);
        QCOMPARE(p->path(), asleep);
        p->closeMedia();
    }

    void minimised() {
        MpvPlayer* p = MpvPlayer::instance();
        const QString film = sound("minimised", 60);
        Settings::instance()->setPauseWhenMinimised(true);
        auto* window = new QQuickWindow; // never shown; App keeps it
        App::instance()->attachWindow(window);
        p->open(film, 0);
        QVERIFY(plays(film));
        QVERIFY(p->playingNow());
        window->setWindowStates(Qt::WindowMinimized);
        QVERIFY(!p->playingNow());
        window->setWindowStates(Qt::WindowNoState);
        QVERIFY(p->playingNow());
        // The media keys while it is minimised: play, then pause.
        window->setWindowStates(Qt::WindowMinimized);
        QVERIFY(!p->playingNow());
        p->play();
        p->pause();
        window->setWindowStates(Qt::WindowNoState);
        QTest::qWait(50);
        QVERIFY(!p->playingNow());
        // Paused before: stays paused.
        window->setWindowStates(Qt::WindowMinimized);
        window->setWindowStates(Qt::WindowNoState);
        QVERIFY(!p->playingNow());
        Settings::instance()->setPauseWhenMinimised(false);
        p->closeMedia();
    }

    // --- Updates --------------------------------------------------------------------------------------------
    static QByteArray release(const QString& tag, const QString& url, const QByteArray& file, QJsonObject extra = {}) {
        QJsonObject asset{{"name", "SyncPlay-Setup-" + tag.mid(1) + ".exe"}, {"browser_download_url", url}, {"size", file.size()},
                          {"digest", "sha256:" + QString::fromLatin1(QCryptographicHash::hash(file, QCryptographicHash::Sha256).toHex())}};
        for (const char* k : {"digest", "name", "size"})
            if (extra.contains(k))
                asset[k] = extra.take(k);
        QJsonObject o{{"tag_name", tag}, {"assets", QJsonArray{asset}}};
        for (auto it = extra.begin(); it != extra.end(); ++it)
            o[it.key()] = it.value();
        return QJsonDocument(o).toJson();
    }

    void updateRules() {
        QVERIFY(Updater::newer("v2.0.1", "2.0.0") && Updater::newer("2.10.0", "2.9.9") && Updater::newer("3", "2.9.9"));
        QVERIFY(!Updater::newer("2.0.0", "2.0.0") && !Updater::newer("1.9.9", "2.0.0") && !Updater::newer("", "2.0.0"));
        const QString good = "https://github.com/AMIRSRAD/SyncPlay/releases/download/v2.1.0/SyncPlay-Setup-2.1.0.exe";
        Updater::Release r = Updater::parse(release("v2.1.0", good, "abc"), "2.0.0");
        QCOMPARE(r.version, "2.1.0");
        QCOMPARE(r.installerUrl, good);
        QCOMPARE(r.size, 3);
        QCOMPARE(r.sha256.size(), 64);
        QVERIFY(Updater::parse(release("v2.0.0", good, "abc"), "2.0.0").version.isEmpty());
        QVERIFY(Updater::parse(release("v2.1.0", good, "abc", {{"draft", true}}), "2.0.0").version.isEmpty());
        QVERIFY(Updater::parse(release("v2.1.0", good, "abc", {{"prerelease", true}}), "2.0.0").version.isEmpty());
        QVERIFY(Updater::parse(release("v2.1.0<b>", good, "abc"), "2.0.0").version.isEmpty());
        QVERIFY(Updater::parse("no json", "2.0.0").version.isEmpty());
        // Known, but nothing to install without a checksum or from elsewhere.
        for (const QJsonObject& bad : {QJsonObject{{"digest", QJsonValue()}}, QJsonObject{{"digest", "sha256:12"}}, QJsonObject{{"digest", "md5:" + QString(64, 'a')}},
                                       QJsonObject{{"name", "Other.exe"}}, QJsonObject{{"size", 0}}}) {
            r = Updater::parse(release("v2.1.0", good, "abc", bad), "2.0.0");
            QCOMPARE(r.version, "2.1.0");
            QVERIFY(r.installerUrl.isEmpty());
        }
        for (const char* url : {"http://github.com/AMIRSRAD/SyncPlay/releases/download/x.exe", "https://github.com.evil.example/AMIRSRAD/SyncPlay/releases/download/x.exe",
                                "https://github.com/Other/SyncPlay/releases/download/x.exe", "http://127.0.0.1:1/x.exe"})
            QVERIFY2(Updater::parse(release("v2.1.0", url, "abc"), "2.0.0").installerUrl.isEmpty(), url);
    }

    void updateDownload() {
        FakeServer server;
        QByteArray file(3 << 20, Qt::Uninitialized);
        for (int i = 0; i < file.size(); ++i)
            file[i] = char(i * 7 + (i >> 9));
        server.answers["/latest"] = {200, release("v2.1.0", server.url("/setup"), file)};
        server.answers["/setup"] = {200, file};
        Updater u(server.url("/latest"), dir("update"), "2.0.0");
        Updater::Release found;
        bool answered = false, ok = false;
        u.check([&](bool o, const Updater::Release& r) { answered = true; ok = o; found = r; });
        QTRY_VERIFY(answered);
        QVERIFY(ok);
        QCOMPARE(found.version, "2.1.0");

        QString path, error;
        double last = 0;
        const auto get = [&] {
            path = error = {};
            bool done = false;
            u.download(found, [&](double p) { last = p; }, [&](const QString& f, const QString& e) { path = f; error = e; done = true; });
            return QTest::qWaitFor([&] { return done; }, 10000);
        };
        QVERIFY(get());
        QCOMPARE(error, "");
        QCOMPARE(readFile(path), file);
        QVERIFY(last > .5 && last <= 1);

        // Started only when it is still the same file, which nobody can change meanwhile.
        int launches = 0;
        const auto launch = [&](const QString& f) {
            ++launches;
            QFile w(f);
            const bool safe = !w.open(QIODevice::ReadWrite) && !QFile::remove(f) && !QFile::rename(f, f + "x");
            return safe ? 0UL : 1UL;
        };
        QCOMPARE(Updater::run(path, found.sha256, launch), "");
        QCOMPARE(Updater::run(path, found.sha256, [](const QString&) { return ulong(ERROR_CANCELLED); }), "cancelled");
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadWrite) && f.seek(1000) && f.write("!") == 1);
        f.close();
        QVERIFY(!Updater::run(path, found.sha256, launch).isEmpty());
        QCOMPARE(launches, 1);

        // Damaged, cut short, too long, gone: never a file, always a reason.
        QByteArray damaged = file;
        damaged[5] = char(damaged[5] + 1);
        for (const FakeServer::Answer& a : {FakeServer::Answer{200, damaged}, FakeServer::Answer{200, file.left(1000), file.size()},
                                            FakeServer::Answer{200, file + "x"}, FakeServer::Answer{200, file.left(1000)}, FakeServer::Answer{404, "x"}}) {
            server.answers["/setup"] = a;
            QVERIFY(get());
            QCOMPARE(path, "");
            QVERIFY(!error.isEmpty());
            QCOMPARE(QDir(m_tmp.path() + "/update").entryList(QDir::Files).size(), 0);
        }
        // Refused without a checksum, before anything is fetched.
        const qsizetype before = server.requests.size();
        found.sha256.clear();
        QVERIFY(get());
        QVERIFY(path.isEmpty() && !error.isEmpty() && server.requests.size() == before);
    }

    void updateInTheApp() {
        App* app = App::instance();
        QSignalSpy toasts(app, &App::toastRequested);
        app->checkForUpdates(); // test mode without a local server: nothing may happen
        QTest::qWait(50);
        QCOMPARE(toasts.count(), 0);
        FakeServer server;
        const QByteArray file(200000, 'x');
        server.answers["/latest"] = {200, release("v99.0.0", server.url("/setup"), file)};
        server.answers["/setup"] = {200, file};
        qputenv("SYNCPLAY_UPDATE_URL", server.url("/latest").toLatin1());
        app->checkForUpdates();
        QTRY_COMPARE(app->updateVersion(), "99.0.0");
        QVERIFY(server.requests[0].contains("User-Agent: SyncPlay"));
        app->installUpdate();
        QVERIFY(app->updateBusy());
        QTRY_VERIFY(!app->updateBusy());
        QCOMPARE(toasts.count(), 0);
        QVERIFY(QFile::exists(Settings::dataDir() + "/update/SyncPlay-Setup-99.0.0.exe"));
        server.answers["/latest"] = {500, "x"};
        app->checkForUpdates();
        QTRY_COMPARE(toasts.count(), 1);
        QCOMPARE(app->updateVersion(), "99.0.0"); // a failed look forgets nothing
        qunsetenv("SYNCPLAY_UPDATE_URL");
    }

    // --- yt-dlp ---------------------------------------------------------------------------------------------
    // The fake yt-dlp is this program: started under that name it only says a version (see main).
    void ytDlpInTheApp() {
        App* app = App::instance();
        QSignalSpy toasts(app, &App::toastRequested);
        app->updateYtDlp(); // test mode without a local server: nothing may happen
        QCOMPARE(app->ytDlpState(), "idle");
        QCOMPARE(app->ytDlpVersion(), "");

        FakeServer server;
        const QByteArray self = readFile(QCoreApplication::applicationFilePath());
        const auto publish = [&](const QByteArray& program) {
            server.answers["/yt-dlp.exe"] = {200, program};
            server.answers["/SHA2-256SUMS"] = {200, QByteArray(64, 'a') + "  yt-dlp\n" +
                QCryptographicHash::hash(program, QCryptographicHash::Sha256).toHex() + "  yt-dlp.exe\n" + QByteArray(64, 'b') + "  yt-dlp_x86.exe\n"};
        };
        const auto update = [&] {
            toasts.clear();
            app->updateYtDlp();
            if (!app->ytDlpBusy())
                return QString("not started");
            if (!QTest::qWaitFor([&] { return app->ytDlpState() != "busy"; }, 20000))
                return QString("no end");
            return app->ytDlpState();
        };
        const QString tools = Settings::dataDir() + "/tools", exe = tools + "/yt-dlp.exe";
        qputenv("SYNCPLAY_YTDLP_URL", server.url().toLatin1());

        publish(self);
        qputenv("FAKE_YTDLP_VERSION", "2026.12.12");
        QCOMPARE(update(), "done");
        QCOMPARE(app->ytDlpVersion(), "2026.12.12");
        QCOMPARE(readFile(exe), self);
        QCOMPARE(toasts.count(), 1);
        QVERIFY(toasts[0][0].toString().contains("2026.12.12"));

        const qsizetype before = server.requests.size();
        QCOMPARE(update(), "newest");
        QCOMPARE(server.requests.size(), before + 1); // only the list

        // Whatever goes wrong, the working one stays and says so.
        const auto stays = [&] {
            return update() == "error" && readFile(exe) == self && toasts.count() == 1 && toasts[0][1] == "bad" &&
                   QDir(tools).entryList(QDir::Files) == QStringList("yt-dlp.exe") && app->ytDlpVersion() == "2026.12.12";
        };
        publish(self + "2");
        qputenv("FAKE_YTDLP_VERSION", "error: something is missing");
        QVERIFY2(stays(), "a program that does not answer with a version");
        qputenv("FAKE_YTDLP_VERSION", "2027.01.05");
        publish("MZ this is no program");
        QVERIFY2(stays(), "a program that does not start");
        publish(self + "2");
        server.answers["/yt-dlp.exe"].body[2000] = char(server.answers["/yt-dlp.exe"].body[2000] + 1);
        QVERIFY2(stays(), "damaged");
        server.answers["/yt-dlp.exe"] = {200, self.left(5000), self.size()};
        QVERIFY2(stays(), "cut short");
        server.answers["/yt-dlp.exe"] = {404, "x"};
        QVERIFY2(stays(), "gone");
        server.answers["/SHA2-256SUMS"] = {200, "<html>no list</html>"};
        QVERIFY2(stays(), "no list");

        // The old one is replaced even while it runs.
        QProcess running;
        running.start(exe, {"--stay"});
        QVERIFY(running.waitForReadyRead(10000));
        publish(self + "3");
        QCOMPARE(update(), "done");
        QCOMPARE(app->ytDlpVersion(), "2027.01.05");
        QCOMPARE(readFile(exe), self + "3");
        QCOMPARE(running.state(), QProcess::Running);
        running.closeWriteChannel();
        QVERIFY(running.waitForFinished(5000));
        qunsetenv("SYNCPLAY_YTDLP_URL");
        // The version of a real one is in its file information; this program has none.
        QCOMPARE(YtDlp::versionOf(exe), "");
        QCOMPARE(YtDlp::versionOf("C:/not/there.exe"), "");
        // The real one, where the installer build has fetched it.
        const QString real = SYNCPLAY_TEST_DIR "/../../packaging/tools/yt-dlp.exe";
        if (!QFile::exists(real))
            return;
        publish(readFile(real));
        qputenv("SYNCPLAY_YTDLP_URL", server.url().toLatin1());
        QCOMPARE(update(), "done");
        qunsetenv("SYNCPLAY_YTDLP_URL");
        QVERIFY(!YtDlp::versionOf(real).isEmpty());
        QCOMPARE(app->ytDlpVersion(), YtDlp::versionOf(real));
    }

    // --- Subtitles -------------------------------------------------------------------------------------------
    void subtitleRules() {
        const QString path = dir("subs") + "/فیلم.mkv";
        QByteArray data(200000, '\0');
        data[0] = 1;                   // 1 in the first word
        data[data.size() - 8] = 2;     // 2 in the last
        writeFile(path, data);
        QCOMPARE(SubtitleRules::fingerprint(path), QStringLiteral("%1").arg(200003, 16, 16, QLatin1Char('0')));
        writeFile(path, "short");
        QCOMPARE(SubtitleRules::fingerprint(path), "");
        QCOMPARE(SubtitleRules::query("00ff", "My Film & Co", "fa, EN"),
                 "languages=en%2Cfa&moviehash=00ff&order_by=download_count&order_direction=desc&query=my%20film%20%26%20co");
        QCOMPARE(SubtitleRules::safeName("..\\..\\evil.exe", "9"), "_.._evil.exe-9.srt");
        QCOMPARE(SubtitleRules::safeName("Good Film.ASS", "9"), "Good Film-9.ass");
        QCOMPARE(SubtitleRules::safeName("", "9"), "subtitles-9.srt");
        bool ok = true;
        QVERIFY(SubtitleRules::results("{}", &ok).isEmpty() && !ok);
    }

    void subtitleSearch() {
        SubtitleSearch* s = SubtitleSearch::instance();
        Settings::instance()->setOpenSubsApiKey({});
        s->search("x");
        QCOMPARE(s->state(), "error");
        QVERIFY(s->message().contains("key"));
        FakeServer server;
        qputenv("SYNCPLAY_OPENSUBS_URL", server.url().toLatin1());
        Settings::instance()->setOpenSubsApiKey("my-key");
        s->search();
        QCOMPARE(s->state(), "error"); // no film and no words
        server.answers["/subtitles"] = {200, R"({"data":[
            {"attributes":{"language":"en","release":"Popular","download_count":900,"files":[{"file_id":1}]}},
            {"attributes":{"language":"fa","release":"Exact","download_count":3,"moviehash_match":true,"files":[{"file_id":2}]}},
            {"attributes":{"language":"en","release":"","download_count":950,"files":[{"file_id":3,"file_name":"n.srt"}]}},
            {"attributes":{"language":"en","release":"No file","files":[]}}, 5]})"};
        s->search("Night Train");
        QCOMPARE(s->state(), "searching");
        QTRY_COMPARE(s->state(), "results");
        QCOMPARE(s->results().size(), 3);
        QCOMPARE(s->results()[0].toMap()["name"].toString(), "Exact");
        QCOMPARE(s->results()[0].toMap()["exact"].toBool(), true);
        QCOMPARE(s->results()[1].toMap()["name"].toString(), "n.srt");
        QCOMPARE(s->results()[1].toMap()["downloads"].toInt(), 950);
        const QByteArray request = server.requests.last();
        QVERIFY(request.contains("query=night%20train") && request.contains("Api-Key: my-key"));

        server.answers["/download"] = {200, QJsonDocument(QJsonObject{{"link", server.url("/file")}, {"file_name", "Night.srt"}}).toJson()};
        server.answers["/file"] = {200, "1\n00:00:01,000 --> 00:00:02,000\nHi\n"};
        s->download("2");
        QCOMPARE(s->state(), "downloading");
        QTRY_COMPARE(s->state(), "results");
        QVERIFY(readFile(Settings::dataDir() + "/subtitles/Night-2.srt").contains("Hi"));
        QVERIFY(server.requests[server.requests.size() - 2].contains("\"file_id\":2"));
        QVERIFY(!server.requests.last().contains("my-key")); // the key goes to OpenSubtitles only

        // Closing the window ends the search, not the download; what then fails is said in a toast.
        QSignalSpy toasts(App::instance(), &App::toastRequested);
        QFile::remove(Settings::dataDir() + "/subtitles/Night-3.srt");
        s->download("3");
        s->reset();
        QCOMPARE(s->state(), "idle");
        QTRY_COMPARE(toasts.count(), 1); // no film is open here: not added, and no "added"
        QVERIFY(toasts[0][0].toString().contains("another film"));
        QVERIFY(QFile::exists(Settings::dataDir() + "/subtitles/Night-3.srt"));
        QCOMPARE(s->state(), "idle");
        QCOMPARE(s->message(), "");
        server.answers["/download"] = {406, "{}"};
        s->download("3");
        s->search("Night Train"); // another search meanwhile keeps its own state
        QTRY_COMPARE(toasts.count(), 2);
        QVERIFY(toasts[1][0].toString().contains("today"));
        QTRY_COMPARE(s->state(), "results");
        QCOMPARE(s->results().size(), 3);

        for (const auto& [status, word] : {std::pair{401, "key"}, {406, "today"}, {429, "busy"}, {500, "500"}}) {
            server.answers["/download"] = {status, "{}"};
            s->download("2");
            QTRY_COMPARE(s->state(), "error");
            QVERIFY2(s->message().contains(word), qPrintable(s->message()));
        }
        server.answers["/subtitles"] = {200, R"({"data":[]})"};
        s->search("nothing");
        QTRY_COMPARE(s->state(), "idle");
        QVERIFY(!s->message().isEmpty());
        server.close();
        s->search("offline");
        QTRY_COMPARE_WITH_TIMEOUT(s->state(), "error", 15000);
        s->reset();
        QCOMPARE(s->state(), "idle");
    }

    void webRules() {
        Http::Request r;
        r.url = "http://example.com/"; // no plain http to anyone but this PC
        QCOMPARE(Http::get(r).status, 0);
        r.url = "file:///C:/Windows/win.ini";
        QCOMPARE(Http::get(r).status, 0);
    }

    // --- The rest -----------------------------------------------------------------------------------------------
    void arguments() {
        App* app = App::instance();
        QSignalSpy invites(app, &App::inviteReceived), toasts(app, &App::toastRequested);
        app->openArguments({"--ui=player,theme=pop", "", "--syncplay://join?code=A"});
        QTest::qWait(100);
        QCOMPARE(invites.count() + toasts.count(), 0);
        app->openArguments({"syncplay://join?code=AB2&url=ws%3A%2F%2F10.0.0.2%3A49152"});
        QCOMPARE(invites.count(), 1);
        QCOMPARE(invites[0][0].toString(), "AB2");
        QCOMPARE(invites[0][1].toString(), "10.0.0.2:49152");
        QCOMPARE(invites[0][3].toBool(), false);
        app->openArguments({"syncplay://join?code=AB2&url=file%3A%2F%2Fx"});
        QCOMPARE(invites.count(), 1);
        QCOMPARE(toasts.count(), 1);
        app->openArguments({"D:/not/there/Film.mkv"});
        QTRY_COMPARE(toasts.count(), 2);
        QVERIFY(toasts[1][0].toString().contains("Film.mkv"));
        app->dropped({QUrl::fromLocalFile(dir("empty folder"))}, false);
        QTRY_COMPARE(toasts.count(), 3);
        app->pickAudio(); // no film
        app->pickSubtitle();
        QCOMPARE(toasts.count(), 5);
        QVERIFY(toasts[3][0].toString().startsWith("Open a film first") && toasts[4][0].toString().startsWith("Open a film first"));
        app->copyText("not on the real clipboard");
        QCOMPARE(app->clipboardText(), "not on the real clipboard");
    }

    void formats() {
        QCOMPARE(App::formatTime(0), "0:00");
        QCOMPARE(App::formatTime(245.9), "4:05");
        QCOMPARE(App::formatTime(5025), "1:23:45");
        QCOMPARE(App::formatTime(qQNaN()), "0:00");
        QCOMPARE(App::formatTime(-3), "0:00");
        App* a = App::instance();
        QCOMPARE(a->fileSize(900), "900 bytes");
        QCOMPARE(a->fileSize(1536), "1.5 KB");
        QCOMPARE(a->fileSize(1500.0 * 1024 * 1024), "1.5 GB");
        const QByteArray wav = ShellTools::messageSound();
        QCOMPARE(wav.left(4), "RIFF");
        QCOMPARE(qFromLittleEndian<quint32>(wav.constData() + 4) + 8, quint32(wav.size()));
        qint16 peak = 0;
        for (int i = 44; i < wav.size(); i += 2)
            peak = std::max<qint16>(peak, qAbs(qFromLittleEndian<qint16>(wav.constData() + i)));
        QVERIFY(peak > 1500 && peak < 14000); // audible, soft, not clipped
    }

    void windowMaths() {
        using namespace WindowMath;
        const Monitor main{{0, 0, 1920, 1040}, 96, true}, right{{1920, 0, 5760, 2100}, 192, false};
        const auto same = [](const RECT& a, const RECT& b) { return EqualRect(&a, &b); };
        const Saved normal{{100, 100, 1300, 900}, 96, false};
        QVERIFY(same(place(normal, {main}), normal.normal));
        const auto back = decode(encode({{-1900, 20, -500, 800}, 144, true}));
        QVERIFY(back && back->normal.left == -1900 && back->dpi == 144 && back->maximised);
        for (const char* bad : {"", "2;1;2;3", "1;0;0;500;500;96;0", "2;0;0;5;5;96;0", "2;a;0;500;500;96;0", "2;0;0;500;500;0;0"})
            QVERIFY2(!decode(bad), bad);
        // Its screen is gone: centred on the main one, not larger than it.
        RECT r = place({{2500, 100, 4900, 1700}, 192, false}, {main});
        QVERIFY(same(r, RECT{360, 120, 1560, 920}));
        r = place({{2500, 100, 5700, 2000}, 96, false}, {main});
        QVERIFY(same(r, main.work));
        // Still there.
        r = place({{2500, 100, 4900, 1700}, 192, false}, {main, right});
        QVERIFY(same(r, RECT{2500, 100, 4900, 1700}));
        // The screen's scaling changed: the same size to the eye.
        r = place({{2500, 100, 3700, 900}, 96, false}, {main, right});
        QCOMPARE(width(r), 2400);
        // Title bar above the screen, or only a corner visible: not reachable.
        QVERIFY(place({{100, -300, 1300, 500}, 96, false}, {main}).top >= 0);
        QVERIFY(place({{1880, 100, 3000, 900}, 96, false}, {main}).left < 1000);
        // Snapped to the left half: the invisible borders hang over the edge and that is fine.
        const RECT snapped{-7, 0, 967, 1047};
        QVERIFY(same(place({snapped, 96, false}, {main}), snapped));

        // Maximised and sent to the big screen: the same spot and size to the eye there.
        const Saved there = moved({{100, 100, 1300, 900}, 96, true}, main, right);
        QVERIFY(same(there.normal, RECT{2120, 200, 4520, 1800}) && there.dpi == 192 && there.maximised);
        QVERIFY(same(place(there, {main, right}), there.normal));
        QVERIFY(same(moved({{2120, 200, 5700, 2090}, 192, true}, right, main).normal, RECT{100, 95, 1890, 1040}));

        QCOMPARE(hitTest({300, 30}, 1000, 8, Under::TitleBar), HTCAPTION);
        QCOMPARE(hitTest({300, 30}, 1000, 8, Under::Control), HTCLIENT);
        QCOMPARE(hitTest({900, 30}, 1000, 8, Under::MaxButton), HTMAXBUTTON);
        QCOMPARE(hitTest({300, 3}, 1000, 8, Under::TitleBar), HTTOP);
        QCOMPARE(hitTest({3, 3}, 1000, 8, Under::TitleBar), HTTOPLEFT);
        QCOMPARE(hitTest({997, 3}, 1000, 8, Under::Nothing), HTTOPRIGHT);
        QCOMPARE(hitTest({900, 3}, 1000, 8, Under::MaxButton), HTMAXBUTTON); // buttons keep their upper part
        QCOMPARE(hitTest({900, 0}, 1000, 0, Under::MaxButton), HTMAXBUTTON); // maximised: up to the edge
        QCOMPARE(hitTest({300, 0}, 1000, 0, Under::TitleBar), HTCAPTION);
    }

    void crashes_data() {
        QTest::addColumn<QString>("how");
        for (const char* how : {"access", "abort", "throw", "thread"})
            QTest::newRow(how) << how;
    }
    void crashes() {
        QFETCH(QString, how);
        const QString d = dir("crash فا " + how);
        for (int i = 0; i < 9; ++i)
            writeFile(d + QStringLiteral("/crash-2020010%1-000000.dmp").arg(i), "old");
        int code = 0;
        child({"--child-crash", how}, {{"SYNCPLAY_DATA_DIR", d}}, &code);
        QVERIFY(code != 0);
        const QStringList dumps = QDir(d).entryList({"crash-*.dmp"}, QDir::Files, QDir::Name);
        QCOMPARE(dumps.size(), 6); // the newest five and this one
        QVERIFY(readFile(d + '/' + dumps.last()).startsWith("MDMP"));
    }
};

// --- Children ----------------------------------------------------------------------------------------------------

static void say(const QByteArray& line) {
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

static int waitForQuit(QCoreApplication& app) {
    std::thread([] {
        char buffer[64];
        while (std::fgets(buffer, sizeof(buffer), stdin)) {}
        QMetaObject::invokeMethod(qApp, [] { QCoreApplication::quit(); }, Qt::QueuedConnection);
    }).detach();
    QTimer::singleShot(30000, &app, [] { QCoreApplication::exit(9); });
    return app.exec();
}

static int runChild(QGuiApplication& app, const QStringList& args) {
    if (args[0] == "--child-settings") {
        Settings* s = Settings::instance();
        s->load();
        if (args.value(2) == "--meanwhile")
            writeFile(Settings::dataDir() + "/settings.json", args[3].toUtf8());
        const QJsonObject set = QJsonDocument::fromJson(args[1].toUtf8()).object();
        for (auto it = set.begin(); it != set.end(); ++it) {
            const QMetaProperty p = s->metaObject()->property(s->metaObject()->indexOfProperty(it.key().toLatin1()));
            p.write(s, p.metaType() == QMetaType::fromType<QColor>() ? QVariant(QColor::fromString(it->toString()))
                       : p.metaType() == QMetaType::fromType<QStringList>() ? QVariant(it->toVariant().toStringList()) : it->toVariant());
        }
        s->save();
        QJsonObject out;
        for (int i = s->metaObject()->propertyOffset(); i < s->metaObject()->propertyCount(); ++i) {
            const QMetaProperty p = s->metaObject()->property(i);
            const QVariant v = p.read(s);
            const QColor c = v.value<QColor>();
            out[QLatin1String(p.name())] = p.metaType() == QMetaType::fromType<QColor>() ? QJsonValue(c.isValid() ? c.name(QColor::HexArgb) : "")
                                                                                          : QJsonValue::fromVariant(v);
        }
        QJsonArray films;
        for (int row = 0; row < Library::instance()->rowCount(); ++row) {
            const auto get = [&](int role) { return Library::instance()->data(Library::instance()->index(row), role).toString(); };
            films << QJsonObject{{"path", get(Library::PathRole)}, {"title", get(Library::TitleRole)}, {"leftText", get(Library::LeftTextRole)}};
        }
        out["library"] = films;
        Library::instance()->flush();
        say(QJsonDocument(out).toJson(QJsonDocument::Compact));
        return 0;
    }
    if (args[0] == "--child-receiver") {
        SingleInstance::handOver({});
        SingleInstance::listen([](const QStringList& got) {
            for (const QString& a : got)
                say(a.toUtf8());
        });
        say("ready");
        const int code = waitForQuit(app);
        SingleInstance::stopListening();
        return code;
    }
    if (args[0] == "--child-sender")
        return SingleInstance::handOver(SingleInstance::absolute(args.mid(1))) ? 0 : 1;
    if (args[0] == "--child-v1") {
        // The parts of 1.3.2 that matter here. Visible for Windows, but nowhere on screen.
        const std::wstring name = qEnvironmentVariable("SYNCPLAY_INSTANCE").toStdWString();
        CreateMutexW(nullptr, FALSE, (L"Local\\SyncPlay_SingleInstance" + name).c_str());
        WNDCLASSW c{};
        c.hInstance = GetModuleHandleW(nullptr);
        const std::wstring cls = L"SyncPlay" + name;
        c.lpszClassName = cls.c_str();
        c.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
            if (m == WM_COPYDATA) {
                const auto* d = reinterpret_cast<const COPYDATASTRUCT*>(l);
                if (d->dwData == 0x53504C31)
                    say(QString::fromWCharArray(static_cast<const wchar_t*>(d->lpData)).toUtf8());
                return TRUE;
            }
            return DefWindowProcW(h, m, w, l);
        };
        RegisterClassW(&c);
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.c_str(), L"SyncPlay (Win32 + ImGui)", WS_POPUP | WS_VISIBLE, -9000, -9000, 1, 1,
                        nullptr, nullptr, c.hInstance, nullptr);
        say("ready");
        return waitForQuit(app);
    }
    if (args[0] == "--child-crash") {
        installCrashDumps(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(Settings::dataDir()).utf16()));
        const auto access = [] { *static_cast<volatile int*>(nullptr) = 1; };
        if (args[1] == "access")
            access();
        else if (args[1] == "abort")
            abort();
        else if (args[1] == "throw")
            throw std::runtime_error("nobody catches this");
        else
            std::thread(access).join();
    }
    return 3;
}

int main(int argc, char** argv) {
    if (QFileInfo(QString::fromLocal8Bit(argv[0])).fileName().startsWith("yt-dlp")) { // see ytDlpInTheApp
        if (argc > 1 && !qstrcmp(argv[1], "--stay")) {
            say("here");
            std::getchar();
            return 0;
        }
        say(qgetenv("FAKE_YTDLP_VERSION"));
        return argc == 3 && !qstrcmp(argv[2], "--version") ? 0 : 2;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // a planned crash shows no box
    qputenv("SYNCPLAY_TEST", "1");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    std::unique_ptr<QTemporaryDir> data;
    if (!qEnvironmentVariableIsSet("SYNCPLAY_DATA_DIR") || argc < 2 || !QByteArray(argv[1]).startsWith("--child")) {
        data = std::make_unique<QTemporaryDir>();
        qputenv("SYNCPLAY_DATA_DIR", data->path().toUtf8());
        qunsetenv("SYNCPLAY_V1_DIR");
    }
    QGuiApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");
    if (app.arguments().value(1).startsWith("--child"))
        return runChild(app, app.arguments().mid(1));
    auto t = std::make_unique<ServicesTests>();
    const int result = runTests(t.get(), app.arguments());
    delete MpvPlayer::instance();
    t.reset(); // the temporary folders: nothing else removes them
    data.reset();
    TerminateProcess(GetCurrentProcess(), UINT(result)); // singletons of the app are never torn down
    return result;
}

#include "services_tests.moc"
