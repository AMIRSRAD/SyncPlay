// Control without a room: it drives the player directly.
#include "Fakes.h"

#include <QSignalSpy>

#include "Control.h"
#include "MpvPlayer.h"
#include "Settings.h"

CASE(control_alone) {
    Control& c = *Control::instance();
    c.toggle(); // nothing open: nothing breaks
    c.seek(5);
    film() = Film();
    filmLoaded("C:/film.mkv", "Film", 100);
    c.toggle();
    CHECK(film().playing);
    c.toggle();
    CHECK(!film().playing);

    // The arrow key pressed five times quickly means fifty seconds, though the film lags behind.
    film().slowSeeks = true;
    film().seeks.clear();
    for (int i = 0; i < 5; ++i) c.seekBy(10);
    SAME(c.target(), 50.0);
    CHECK(pump(1000, [] { return !film().seeks.isEmpty() && film().seeks.last() == 50.0; }));
    CHECK(film().seeks.size() <= 3); // and the player is not flooded
    filmLanded();
    pump(20);
    SAME(film().now(), 50.0);
    c.seekBy(-10);
    SAME(c.target(), 40.0);
    film().slowSeeks = false;
    pump(200);
    filmLanded();
    c.seek(1e9);
    SAME(c.target(), 100.0);
    c.seek(-5);
    SAME(c.target(), 0.0);
    c.seek(std::nan(""));
    SAME(c.target(), 0.0);
    pump(200);
    filmLanded();

    c.setSpeed(99);
    SAME(film().speed, 4.0);
    c.setSpeed(0);
    SAME(film().speed, 0.25);
    c.setSpeed(1.25);
    SAME(Settings::instance()->speed(), 1.25);

    // Play at the end starts again; play after a lost stream fetches it again.
    film().time = 100; film().ended = true; film().playing = false; film().seeks.clear();
    c.play();
    CHECK(!film().seeks.isEmpty() && film().seeks[0] == 0.0 && film().playing);
    filmFailed();
    c.toggle();
    SAME(film().retries, 1);
}

// With the bar hidden these words over the film are the only sign that the key was heard.
CASE(control_says_what_it_did) {
    Control& c = *Control::instance();
    QStringList said;
    QObject::connect(MpvPlayer::instance(), &MpvPlayer::osd, [&](const QString& t) { said.append(t); });
    c.seekBy(5);
    c.setSpeed(2);
    CHECK(said.isEmpty()); // nothing is open
    film() = Film();
    filmLoaded("C:/film.mkv", "Film", 7200);
    c.seek(1000);
    CHECK(said.isEmpty());
    for (int i = 0; i < 3; ++i) c.seekBy(5);
    c.seekBy(-10);
    c.seekBy(-10);
    SAME(said, (QStringList{"+5 s", "+10 s", "+15 s", QString::fromUtf8("\u221210 s"), QString::fromUtf8("\u221220 s")}));
    said.clear();
    pump(900);
    c.seekBy(-60);
    c.seekBy(-30);
    pump(900);
    c.seekBy(0.5);
    SAME(said, (QStringList{QString::fromUtf8("\u22121 min"), QString::fromUtf8("\u22121 min 30 s"), "+0.5 s"}));
    said.clear();
    c.setSpeed(1.25);
    c.setSpeed(1);
    c.setSpeed(0.01);
    SAME(said, (QStringList{"1.25x", "1x", "0.25x"}));
}

CASE(control_open) {
    Control& c = *Control::instance();
    c.open("  \"C:\\Films\\a b.mkv\" ");
    SAME(film().opened, QStringLiteral("C:\\Films\\a b.mkv"));
    c.open("file:///C:/Films/x%20y.mkv");
    SAME(film().opened, QStringLiteral("C:/Films/x y.mkv"));
    c.open("syncplay://join?code=ABCDEFGH");
    SAME(told().arguments, QStringList{"syncplay://join?code=ABCDEFGH"}); // asks first
    SAME(film().opened, QStringLiteral("C:/Films/x y.mkv"));
    told().arguments.clear();
    const QString link = "SyncPlay://join?code=ABCDEFGH&url=ws%3A%2F%2F10.0.0.2%3A49152";
    for (const QString& pasted : {"  \"" + link + "\" ", "'" + link + "'", "<" + link + ">", QString::fromUtf8("\u201C ") + link + QString::fromUtf8(" \u201D\n"),
                                  "Come and watch with me:\n" + link + "\nTonight at 9"})
        c.open(pasted);
    SAME(told().arguments, QStringList(5, link));
    SAME(film().opened, QStringLiteral("C:/Films/x y.mkv"));
    c.open("'Allo 'Allo.mkv"); // its own quotes
    SAME(film().opened, QStringLiteral("'Allo 'Allo.mkv"));
    c.open("www.youtube.com/watch?v=1");
    SAME(film().opened, QStringLiteral("https://www.youtube.com/watch?v=1"));
    film().opened.clear();
    c.open("   ");
    CHECK(film().opened.isEmpty());
}
