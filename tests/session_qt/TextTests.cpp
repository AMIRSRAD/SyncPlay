// Text, pictures and saved chats: everything that handles what other people send.
#include "Fakes.h"

#include <QBuffer>
#include <QDir>
#include <QImageReader>
#include <QImageWriter>
#include <QRandomGenerator>
#include <QRegularExpression>

#include "ChatHistory.h"
#include "ChatPictures.h"
#include "ChatText.h"

// True when nothing but our own three tags is in there and every & starts a known entity.
static bool onlyOurMarkup(QString html) {
    static const QRegularExpression ours(QStringLiteral(R"x(<a href="(https?://[^"<>]*|t:\d+)">|</a>|<br/?>)x")),
            entities(QStringLiteral("&(amp|lt|gt|quot|#39|nbsp);"));
    html.remove(ours);
    html.remove(entities);
    return !html.contains(u'<') && !html.contains(u'>') && !html.contains(u'&') && !html.contains(u'"');
}
static QString plain(QString html) {
    static const QRegularExpression links(QStringLiteral("</?a[^>]*>")), br(QStringLiteral("<br/?>"));
    html.replace(br, QStringLiteral("\n")).remove(links);
    return html.replace(QStringLiteral("&lt;"), QStringLiteral("<")).replace(QStringLiteral("&gt;"), QStringLiteral(">"))
            .replace(QStringLiteral("&quot;"), QStringLiteral("\"")).replace(QStringLiteral("&#39;"), QStringLiteral("'"))
            .replace(QStringLiteral("&nbsp;"), QStringLiteral(" ")).replace(QStringLiteral("&amp;"), QStringLiteral("&"));
}
static bool linksTo(const QString& text, const QString& href, double length = 7200) {
    return ChatText::rich(text, length).contains(QStringLiteral("<a href=\"%1\">").arg(href));
}
static bool noLink(const QString& text, double length = 7200) { return !ChatText::rich(text, length).contains(QStringLiteral("<a ")); }

CASE(text_markup) {
    CHECK(onlyOurMarkup(ChatText::rich(QStringLiteral("<img src=x onerror=alert(1)><b>&amp;</b>\"'"), 7200)));
    SAME(plain(ChatText::rich(QStringLiteral("a <b> & \"c\""), 0)), QStringLiteral("a <b> & \"c\""));
    CHECK(linksTo("see https://example.com/a?b=1&c=2 now", "https://example.com/a?b=1&amp;c=2"));
    CHECK(noLink("javascript:alert(1)"));
    CHECK(noLink("file:///c:/windows/system32/calc.exe"));
    CHECK(noLink("ftp://example.com/x"));
    CHECK(noLink("https://google.com@evil.example/"));  // shows one site, opens another
    CHECK(onlyOurMarkup(ChatText::rich(QStringLiteral("http://a\"onclick=\"x b"), 7200)));
    CHECK(!ChatText::rich("(https://example.com/x).", 0).contains(QStringLiteral("x).\"")));

    // Whatever is thrown at it, only our own tags come out and no letter is lost.
    const QStringList bits{"<", ">", "&", "\"", "'", "&lt;", "<a href=\"x\">", "http://", "https://a.b/", "58:12", " ", "\n", "1:02:33",
                           "<script>", "t:5", "%00", QString(QChar(0)), QString(QChar(0x202E)), "\u0645", "@", "x", ":", "/", QString(QChar(0xD800))};
    auto* rng = QRandomGenerator::global();
    int bad = 0;
    for (int i = 0; i < 20000; ++i) {
        QString t;
        for (int n = rng->bounded(14); n >= 0; --n) t += bits[rng->bounded(int(bits.size()))];
        const QString c = ChatText::clean(t), html = ChatText::rich(c, 7200);
        if (!onlyOurMarkup(html) || plain(html) != c) {
            if (!bad++) qWarning() << "first bad:" << c << html;
        }
    }
    SAME(bad, 0);
}

CASE(text_times) {
    CHECK(linksTo("at 58:12 wow", "t:3492"));
    CHECK(linksTo("1:02:33", "t:3753"));
    CHECK(noLink("at 58:12", 3000));             // beyond the end of the film
    CHECK(noLink("at 58:12", 0));                // no film
    CHECK(noLink("see you at 9:30 pm"));
    CHECK(noLink("12:345"));
    CHECK(noLink("1:75"));
    CHECK(noLink("16:9:4:3"));
    CHECK(ChatText::hasTimes("58:12"));
    CHECK(!ChatText::hasTimes("5812"));
    CHECK(linksTo(QString::fromUtf8("به 58:12 برو"), "t:3492"));
}

CASE(text_hostile) {
    SAME(ChatText::clean(QString::fromLatin1("a\0b", 3)), QStringLiteral("ab"));
    // "exe.jpg" tricks: overrides and isolates go, the joiners Persian needs stay.
    SAME(ChatText::clean(QStringLiteral("ab\u202Egpj.exe\u2066x")), QStringLiteral("abgpj.exex"));
    SAME(ChatText::clean(QString::fromUtf8("می\u200Cخواهم")), QString::fromUtf8("می\u200Cخواهم"));
    QString zalgo = QStringLiteral("H");
    for (int i = 0; i < 500; ++i) zalgo += QChar(0x0300 + i % 60);
    CHECK(ChatText::clean(zalgo).size() <= 6);
    SAME(ChatText::clean(QString::fromUtf8("e\u0301 مُحَمَّد")), QString::fromUtf8("e\u0301 مُحَمَّد"));

    QElapsedTimer t;
    t.start();
    const QString huge = ChatText::clean(QString(5'000'000, u'x'));
    CHECK(huge.size() <= ChatText::kMaxMessage + 1 && huge.endsWith(QChar(0x2026)));
    ChatText::rich(ChatText::clean(QString(2000, u'<') + QString(2000, u':')), 7200);
    ChatText::rich(ChatText::clean(QStringLiteral("1:").repeated(100000)), 7200);
    ChatText::rich(ChatText::clean(QStringLiteral("http://").repeated(100000)), 7200);
    CHECK(t.elapsed() < 1000);
    CHECK(ChatText::clean(QStringLiteral("a\n\n\n\n\n\n\n\nb")).count(u'\n') <= 2);

    SAME(ChatText::cleanLine("  Sa\nra\t", 40), QStringLiteral("Sa ra"));
    SAME(ChatText::cleanLine(QStringLiteral("\u202E\u200B "), 40, "Guest"), QStringLiteral("Guest"));
    CHECK(ChatText::cleanLine(QString(1000, u'n'), 40).size() <= 41);
}

CASE(text_direction_and_emoji) {
    CHECK(ChatText::rightToLeft(QString::fromUtf8("سلام hi")));
    CHECK(!ChatText::rightToLeft(QString::fromUtf8("hi سلام")));
    CHECK(ChatText::rightToLeft(QString::fromUtf8("123 سلام")));
    CHECK(ChatText::rightToLeft(QString::fromUtf8("😀 שלום")));
    CHECK(!ChatText::rightToLeft(QString()));
    for (const char* e : {"😀", "😀😀😀", "👨‍👩‍👧‍👦", "❤️", "🇮🇷", "👍🏽", "🏴󠁧󠁢󠁥󠁮󠁧󠁿"})
        SAME(ChatText::bigEmoji(ChatText::clean(QString::fromUtf8(e))) ? QString() : QString::fromUtf8(e), QString());
    for (const char* e : {"😀😀😀😀", "1", "#", "a😀", "", " ", "12", "👍 ok"})
        CHECK(!ChatText::bigEmoji(QString::fromUtf8(e)));
    CHECK(ChatText::isEmoji(QString::fromUtf8("👍")) && !ChatText::isEmoji(QString::fromUtf8("👍👍")) && !ChatText::isEmoji("lol"));
    CHECK(!ChatText::isEmoji(QStringLiteral("<b>")));
}

// ---------------------------------------------------------------- pictures

static QByteArray bytesOf(const QImage& image, const char* format) {
    QByteArray out;
    QBuffer b(&out);
    b.open(QIODevice::WriteOnly);
    QImageWriter w(&b, format);
    w.setText(QStringLiteral("Comment"), QStringLiteral("taken-at-home-52.1234"));
    w.write(image);
    return out;
}
static QString fileWith(const QString& name, const QByteArray& data) {
    QFile f(scratch(name));
    if (f.open(QIODevice::WriteOnly)) f.write(data);
    return f.fileName();
}
static quint32 crc(const QByteArray& d) {
    quint32 c = ~0u;
    for (const char ch : d) {
        c ^= quint8(ch);
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

CASE(pictures) {
    const QString folder = scratch("pictures");
    QImage photo(3000, 1500, QImage::Format_RGB32);
    photo.fill(Qt::darkCyan);

    // A phone photo: smaller, and without the hidden extras.
    const auto a = ChatPictures::take(fileWith("photo.bin", bytesOf(photo, "jpg")), folder);
    CHECK(!a.path.isEmpty());
    SAME(a.size, QSize(2048, 1024));
    QFile f(a.path);
    CHECK(f.open(QIODevice::ReadOnly) && !f.readAll().contains("taken-at-home"));
    SAME(ChatPictures::sizeHint(QFileInfo(a.path).fileName()), QSize(2048, 1024));
    SAME(QFileInfo(a.path).size(), a.bytes);

    // The name is not trusted, the content is.
    CHECK(ChatPictures::take(fileWith("cat.png", "MZ\x90 this is a program"), folder).path.isEmpty());
    CHECK(ChatPictures::take(fileWith("cat.svg", "<svg xmlns='http://www.w3.org/2000/svg'/>"), folder).path.isEmpty());
    CHECK(ChatPictures::take(fileWith("cut.png", bytesOf(photo, "png").first(60)), folder).path.isEmpty());
    CHECK(ChatPictures::take(fileWith("none.png", ""), folder).path.isEmpty());
    CHECK(ChatPictures::take(scratch("missing.png"), folder).path.isEmpty());

    // A tiny file that says it is 60000 x 60000: refused before anything is decoded.
    QByteArray bomb = bytesOf(QImage(4, 4, QImage::Format_RGB32), "png");
    QByteArray head = bomb.mid(12, 17); // "IHDR" + data
    for (int at : {4, 8}) { head[at] = 0; head[at + 1] = 0; head[at + 2] = char(0xEA); head[at + 3] = 0x60; }
    bomb.replace(12, 17, head);
    const quint32 c = crc(head);
    for (int i = 0; i < 4; ++i) bomb[29 + i] = char(c >> (24 - 8 * i));
    QElapsedTimer t;
    t.start();
    CHECK(ChatPictures::take(fileWith("bomb.png", bomb), folder).path.isEmpty());
    CHECK(t.elapsed() < 500);

    CHECK(ChatPictures::take(fileWith("big.png", bytesOf(photo, "png") + QByteArray(9 * 1024 * 1024, 'x')), folder).path.isEmpty());
    SAME(ChatPictures::formatOf(QByteArray("GIF89a.........")), QByteArray("gif"));

    for (const char* n : {"photo-99999x99999-0123456789abcdef.png", "a-0x5-0123456789abcdef.png", "../x.png", "x-10x10.png"})
        CHECK(!ChatPictures::sizeHint(QString::fromLatin1(n)).isValid());

    // The folder does not grow for ever.
    for (int i = 0; i < 5; ++i) ChatPictures::save(photo, folder, "x");
    ChatPictures::prune(folder, 1);
    CHECK(QDir(folder).entryList(QDir::Files).size() <= 1);
}

// ---------------------------------------------------------------- saved chats

static QList<ChatRow> load(ChatHistory& h, const QString& key, bool code = false) {
    QList<ChatRow> rows;
    bool done = false;
    h.open(key, code, [&](QList<ChatRow> r) { rows = std::move(r); done = true; });
    CHECK(pump(5000, [&] { return done; }));
    return rows;
}
static ChatRow message(const QString& id, const QString& text) {
    ChatRow r;
    r.id = id;
    r.sender = QStringLiteral("Sara");
    r.text = text;
    r.at = 1'790'000'000'000;
    return r;
}

CASE(history_disk) {
    const QString folder = scratch("chat");
    {
        ChatHistory h(folder);
        CHECK(load(h, "K7M2QX4P", true).isEmpty());
        for (int i = 0; i < 50; ++i) h.add(message(QStringLiteral("m%1").arg(i), QStringLiteral("line %1 \u0645\n<b>").arg(i)));
        h.reaction("m3", QString::fromUtf8("👍"), true, "Nima", false);
        h.reaction("m3", QString::fromUtf8("👍"), true, {}, true);
        h.reaction("m4", QString::fromUtf8("👍"), true, "Nima", false);
        h.reaction("m4", QString::fromUtf8("👍"), false, "Nima", false);
        h.flush(3000);
    }
    QStringList files = QDir(folder).entryList({"*.jsonl"}, QDir::Files);
    SAME(files.size(), qsizetype(1));
    QByteArray all = files[0].toLatin1();
    for (const auto& n : QDir(folder).entryList(QDir::Files)) {
        QFile f(folder + '/' + n);
        CHECK(f.open(QIODevice::ReadOnly));
        all += f.readAll();
    }
    CHECK(!all.contains("K7M2QX4P") && !all.contains("k7m2qx4p") && !all.contains("K7M2-QX4P"));

    // Half a line at the end (power cut), rubbish in the middle: the rest survives.
    const QString path = folder + '/' + files[0];
    {
        QFile f(path);
        CHECK(f.open(QIODevice::ReadWrite));
        QByteArray data = f.readAll();
        data.insert(data.indexOf('\n') + 1, QByteArrayLiteral("{\"i\":5,,\n\xff\xfe\x00 rubbish\n[1,2]\n{}\n"));
        data += "{\"k\":\"t\",\"i\":\"half";
        f.seek(0);
        f.write(data);
    }
    {
        ChatHistory h(folder);
        const auto rows = load(h, "K7M2QX4P", true);
        SAME(rows.size(), qsizetype(50));
        SAME(rows[1].text, QStringLiteral("line 1 \u0645\n<b>"));
        SAME(rows[3].reactions.size(), qsizetype(1));
        CHECK(rows[3].reactions[0].mine && rows[3].reactions[0].who == QStringList{"Nima"});
        CHECK(rows[4].reactions.isEmpty());
        CHECK(load(h, "SOMEOTHERCODE", true).isEmpty());
        h.add(message("other", "x"));
        h.flush(3000);
        SAME(QDir(folder).entryList({"*.jsonl"}, QDir::Files).size(), qsizetype(2));
        h.removeRoom();
        h.flush(3000);
        SAME(load(h, "K7M2QX4P", true).size(), qsizetype(50));
        h.removeAll();
        h.flush(3000);
        SAME(QDir(folder).entryList({"*.jsonl"}, QDir::Files).size(), qsizetype(0));
    }
}

CASE(history_caps) {
    const QString folder = scratch("chat");
    ChatHistory h(folder);
    load(h, "host:sara");
    for (int i = 0; i < ChatHistory::kMaxRows + 3000; ++i) h.add(message(QStringLiteral("m%1").arg(i), QStringLiteral("text")));
    h.close();
    const auto rows = load(h, "host:sara");
    CHECK(rows.size() <= ChatHistory::kMaxRows && rows.size() >= ChatHistory::kMaxRows / 2);
    SAME(rows.last().id, QStringLiteral("m%1").arg(ChatHistory::kMaxRows + 2999));
    // Same person, other room key: not the same chat.
    CHECK(load(h, "host:nima").isEmpty());
}
