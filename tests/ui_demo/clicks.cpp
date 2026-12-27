// Presses every visible button and every shortcut of the state chosen with --ui=, with events made
// inside the process (no real mouse, no focus). Reports buttons that change nothing and any QML error.
#include "clicks.h"

#include <QAccessible>
#include <QQuickItem>
#include <QtTest/QTest>
#include <qpa/qwindowsysteminterface.h>

#include "App.h"
#include "Session.h"
#include "Settings.h"
#include "calls.h"

namespace {
QStringList errors;
QtMessageHandler before = nullptr;
void onMessage(QtMsgType t, const QMessageLogContext& c, const QString& m) {
    if (t != QtDebugMsg && t != QtInfoMsg) errors << m;
    before(t, c, m);
}
bool shown(const QQuickItem* i) {
    for (; i; i = i->parentItem()) if (!i->isVisible() || i->opacity() < .05) return false;
    return true;
}
void walk(QQuickItem* i, const std::function<void(QQuickItem*)>& f) {
    if (!i->isVisible() || i->opacity() < .05) return;
    f(i);
    for (QQuickItem* c : i->childItems()) walk(c, f);
}
QString labelOf(QQuickItem* i) {
    if (QAccessibleInterface* a = QAccessible::queryAccessibleInterface(i)) if (const QString n = a->text(QAccessible::Name); !n.isEmpty()) return n;
    for (const char* p : {"label", "text", "title", "name"})
        if (const QString s = i->property(p).toString(); !s.isEmpty()) return s;
    return QString::fromLatin1(i->metaObject()->className());
}
QRectF sceneRect(QQuickItem* i) { return i->mapRectToScene(QRectF(0, 0, i->width(), i->height())); }
QObjectList popups(QQuickWindow* w) {
    QObjectList l;
    for (QObject* o : w->findChildren<QObject*>())
        if (o->inherits("QQuickPopup") && o->property("opened").toBool() && !QByteArray(o->metaObject()->className()).startsWith("Tip")) l << o;
    return l;
}
}

int runClicks(QQuickWindow* w) {
    before = qInstallMessageHandler(onMessage);
    QWindowSystemInterface::handleFocusWindowChanged<QWindowSystemInterface::SynchronousDelivery>(w);
    Settings::instance()->setReduceMotion(true);
    QTest::qWait(700);
    QObject* driver = w->findChild<QObject*>("test");
    QQuickItem* root = w->contentItem();
    QStringList settingsChanged;
    // Everything on screen as text: what is visible, where, and what it says.
    auto picture = [&] {
        QString s;
        walk(root, [&](QQuickItem* i) {
            const QString n = i->metaObject()->className();
            if (n.contains("Spinner") || n.contains("Typing") || n.contains("Tip")) return;
            for (const char* p : {"text", "checked", "name", "currentIndex", "source", "color"}) {
                const QVariant v = i->property(p); if (v.isValid() && !i->property("hovered").toBool()) s += v.toString().left(80) + '|';
            }
        });
        return s + QString::number(popups(w).size());
    };
    auto restore = [&] {
        for (QObject* p : popups(w)) QMetaObject::invokeMethod(p, "close");
        w->setProperty("browsing", false);
        QTest::qWait(30);
        if (driver) QMetaObject::invokeMethod(driver, "run");
        QTest::qWait(70);
    };
    QStringList seen; const QStringList fine{"Minimise"}; int dead = 0, pressed = 0; bool deaf = false;
    for (int round = 0; round < 90; ++round) {
        QQuickItem* next = nullptr; QString id;
        const bool inPopup = !popups(w).isEmpty();
        walk(root, [&](QQuickItem* i) {
            if (next || !i->isEnabled() || !i->inherits("QQuickAbstractButton")) return;
            const QRectF r = sceneRect(i);
            if (r.width() < 4 || !QRectF(0, 0, w->width(), w->height()).contains(r.center())) return;
            for (QQuickItem* p = i->parentItem(); p; p = p->parentItem()) if (p->clip() && !sceneRect(p).contains(r)) return;
            if (inPopup) { bool over = false; for (QQuickItem* p = i; p; p = p->parentItem()) over |= p->inherits("QQuickOverlay"); if (!over) return; }
            const QString k = labelOf(i) + '@' + QString::number(int(r.x() / 12)) + ',' + QString::number(int(r.y() / 12));
            if (seen.contains(k)) return;
            next = i; id = k;
        });
        if (!next) break;
        seen << id; ++pressed;
        const QString label = labelOf(next);
        const QPoint at = sceneRect(next).center().toPoint();
        QAccessibleInterface* const acc = QAccessible::queryAccessibleInterface(next);
        const bool on = acc && (acc->state().checked || acc->state().selected) || next->property("checked").toBool() || next->property("current").toBool() || next->property("on").toBool();
        if (driver && driver->property("quiet").toBool()) QTest::mouseMove(w, at - QPoint(30, 0));   // as a hand does
        QTest::mouseMove(w, at); QTest::qWait(20);
        const QString was = picture(); calls().clear(); QQuickItem* const focus = w->activeFocusItem();
        const auto settings = Settings::instance()->metaObject(); QVariantList v0;
        for (int p = 0; p < settings->propertyCount(); ++p) v0 << settings->property(p).read(Settings::instance());
        QTest::mouseClick(w, Qt::LeftButton, {}, at); QTest::qWait(90);
        bool did = !calls().isEmpty() || picture() != was || w->activeFocusItem() != focus;
        for (int p = 0; p < settings->propertyCount(); ++p) if (settings->property(p).read(Settings::instance()) != v0[p]) { did = true; settings->property(p).write(Settings::instance(), v0[p]); }
        printf("%s %s%s\n", did ? "ok  " : on || fine.contains(label) ? "same" : "DEAD", qPrintable(label), calls().isEmpty() ? "" : qPrintable(" -> " + calls().join(' ')));
        if (!did && !on && !fine.contains(label)) ++dead;
        // Half an emoji or a letter that was lost on the way shows as a question mark.
        QString broken;
        const auto readable = [&](QQuickItem* i) {
            if (broken.isEmpty()) if (const QString t = i->property("text").toString(); !t.isValidUtf16() || t.contains(QChar(0xfffd))) broken = labelOf(i);
        };
        walk(root, readable);
        if (!broken.isEmpty()) { printf("DEAD letters after %s\n", qPrintable(label)); ++dead; }
        restore();
        if (!w->isVisible()) { // that was the button that closes the window
            w->show(); QTest::qWait(50);
            QWindowSystemInterface::handleFocusWindowChanged<QWindowSystemInterface::SynchronousDelivery>(w);
        }
        // Whatever was pressed, the keys must go on working.
        if (popups(w).isEmpty() && !deaf) {
            calls().clear(); QTest::keyClick(w, Qt::Key_F11); QTest::qWait(10);
            deaf = !calls().contains("setFullscreen");
            if (deaf) { printf("DEAD keyboard after %s\n", qPrintable(label)); ++dead; }
        }
    }
    qApp->setProperty("realFullscreen", true);
    // Nothing may lie on anything else: the film, the controls, the chat beside them, the bar on top.
    if (w->property("playerOpen").toBool()) {
        const auto find = [&](const char* type) { QQuickItem* f = nullptr; walk(root, [&](QQuickItem* i) { if (!f && QByteArray(i->metaObject()->className()).startsWith(type)) f = i; }); return f; };
        const auto apart = [&](const char* where) {
            const QQuickItem *chat = find("ChatPanel"), *bar = find("ControlBar"), *title = find("TitleBar"), *film = find("VideoItem");
            bool ok = film && bar;
            const double side = chat ? sceneRect(const_cast<QQuickItem*>(chat)).left() : w->width();
            if (chat) ok = ok && w->property("sideChat").toBool() && side < w->width() - 290;
            for (const QQuickItem* i : {film, bar}) ok = ok && i && sceneRect(const_cast<QQuickItem*>(i)).right() <= side + 1.5;
            if (chat && title && w->property("cinema").toBool()) ok = ok && sceneRect(const_cast<QQuickItem*>(title)).right() <= side + 1;
            if (chat && title && !w->property("carded").toBool()) for (QQuickItem* row : title->childItems()) if (row->isVisible() && row->width() > 200) ok = ok && sceneRect(row).right() <= side + 1;
            if (!ok) for (const QQuickItem* i : {film, bar, title, chat}) if (i) { const QRectF r = sceneRect(const_cast<QQuickItem*>(i)); printf("     %s %.0f to %.0f\n", i->metaObject()->className(), r.left(), r.right()); }
            printf("%s %s: nothing overlaps%s\n", ok ? "ok  " : "DEAD", where, chat ? ", chat beside the film" : ""); dead += !ok;
        };
        auto* set = Settings::instance();
        const QString mode = set->chatMode();
        const bool wasFull = App::instance()->fullscreen();
        for (const char* m : {"side", "float", "hidden"}) {
            set->setChatMode(m);
            for (bool full : {false, true}) {
                App::instance()->setFullscreen(full); QTest::qWait(120);
                apart(qPrintable(QString("%1%2").arg(m, full ? ", full screen" : "")));
                if (w->property("chatMode").toString() != m) { printf("DEAD full screen changed the chat from %s\n", m); ++dead; }
            }
        }
        App::instance()->setFullscreen(wasFull); set->setChatMode(mode); QTest::qWait(200);
    }
    // One click on the film stops nothing; reactions fly inside the film, all of them.
    if (popups(w).isEmpty() && w->property("playerOpen").toBool()) {
        const QRectF film = w->property("filmRect").toRectF();
        calls().clear(); QTest::mouseClick(w, Qt::LeftButton, {}, (film.topLeft() + QPointF(film.width() * .4, film.height() * .4)).toPoint()); QTest::qWait(700);
        const bool still = !calls().contains("toggle") && !calls().contains("pause");
        printf("%s one click on the film stops nothing\n", still ? "ok  " : "DEAD"); dead += !still;
        for (int i = 0; i < 20; ++i) Session::instance()->react("X");
        int seenThem = 0, outside = 0;
        for (int i = 0; i < 24; ++i) {
            QTest::qWait(100);
            walk(root, [&](QQuickItem* e) { if (e->property("rise").isValid()) { ++seenThem; for (QQuickItem* c : e->childItems()) if (!film.adjusted(-1, -1, 1, 1).contains(sceneRect(c))) ++outside; } });
        }
        const bool in = seenThem > 20 && !outside;
        printf("%s reactions stay inside the film (%d looks, %d outside)\n", in ? "ok  " : "DEAD", seenThem, outside); dead += !in;
    }
    // Space belongs to the film again after a click on the controls, also when the message box had the cursor.
    if (popups(w).isEmpty() && (w->property("sideChat").toBool() || w->property("chatMode").toString() == "float") && w->property("playerOpen").toBool()) {
        QWindowSystemInterface::handleFocusWindowChanged<QWindowSystemInterface::SynchronousDelivery>(w); // shortcuts need it; inside this process only
        const QVariant quiet = driver ? driver->property("quiet") : QVariant();
        if (driver) driver->setProperty("quiet", false);       // the whole bar, for the click on it
        QTest::qWait(60);
        QMetaObject::invokeMethod(w, "writeMessage"); QTest::qWait(60);
        calls().clear(); for (char c : QByteArray("hi there")) QTest::keyClick(w, c); QTest::keyClick(w, Qt::Key_Return); QTest::qWait(60);
        const bool sent = calls().contains("send") && !calls().contains("toggle");
        // An empty place on the bar, wherever the theme puts it.
        const auto* bar = qvariant_cast<QQuickItem*>(w->property("controls"));
        QTest::mouseClick(w, Qt::LeftButton, {}, bar->mapToScene({bar->width() / 4, bar->height() - 3}).toPoint()); QTest::qWait(60);
        calls().clear(); QTest::keyClick(w, Qt::Key_Space); QTest::qWait(60);
        const bool back = calls().contains("toggle");
        printf("%s typing a message, %s Space after a click on the bar\n", sent ? "ok  " : "DEAD", back ? "ok  " : "DEAD"); if (!back) qInfo("focus: %s", w->activeFocusItem() ? w->activeFocusItem()->metaObject()->className() : "nothing");
        dead += !sent + !back;
        if (driver) driver->setProperty("quiet", quiet);

        // The message box and the keyboard.
        const auto writes = [&] { const QQuickItem* f = w->activeFocusItem(); return f && f->property("cursorPosition").isValid() && !f->property("readOnly").toBool(); };
        const auto check = [&](bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "DEAD", what); dead += !ok; };
        const auto write = [&] { QMetaObject::invokeMethod(w, "writeMessage"); QTest::qWait(80); };
        write();
        const bool in = writes();
        QTest::keyClick(w, Qt::Key_Escape); QTest::qWait(60);
        check(in && !writes(), "Esc leaves the message box");
        // The same words in the other box, when the chat changes its place while writing.
        write();
        for (char c : QByteArray("half a")) QTest::keyClick(w, c);
        const QString first = Settings::instance()->chatMode();
        Settings::instance()->setChatMode(first == "side" ? "float" : "side"); QTest::qWait(400);
        write();
        check(writes() && w->activeFocusItem()->property("text").toString() == "half a", "what was written moves along");
        w->activeFocusItem()->setProperty("text", QString());
        Settings::instance()->setChatMode(first); QTest::qWait(400);
        write();
        const QString mode = Settings::instance()->chatMode();
        Settings::instance()->setChatMode("hidden"); QTest::qWait(500);
        check(!writes(), "a hidden message box lets go of the keyboard");
        calls().clear(); QTest::keyClick(w, Qt::Key_Space); QTest::qWait(60);
        check(calls().contains("toggle"), "Space works after the chat was hidden");
        Settings::instance()->setChatMode(mode); QTest::qWait(500);
        // The K key of a Persian keyboard writes another letter.
        const auto persian = [&](QEvent::Type t, int key, int scan, int vk, const QString& text) {
            QKeyEvent k(t, key, Qt::NoModifier, quint32(scan), quint32(vk), 0, text);
            QCoreApplication::sendEvent(w, &k); QTest::qWait(60);
        };
        calls().clear(); persian(QEvent::KeyPress, 0x0646, 37, 'K', QString(QChar(0x0646)));
        check(calls().contains("toggle"), "K works on a Persian keyboard");
        write(); calls().clear(); persian(QEvent::KeyPress, 0x0646, 37, 'K', QString(QChar(0x0646)));
        check(!calls().contains("toggle") && writes() && w->activeFocusItem()->property("text").toString() == QString(QChar(0x0646)), "and writes its letter in the message box");
        w->activeFocusItem()->setProperty("text", QString()); QMetaObject::invokeMethod(w, "rest");
        const bool ptt = Settings::instance()->pushToTalk();
        Settings::instance()->setPushToTalk(true); calls().clear();
        persian(QEvent::KeyPress, 0x0630, 48, 'B', QString(QChar(0x0630)));
        const bool on = calls().contains("pushToTalk 1");
        persian(QEvent::KeyRelease, 0x0630, 48, 'B', QString(QChar(0x0630)));
        check(on && calls().contains("pushToTalk 0"), "push to talk on a Persian keyboard");
        Settings::instance()->setPushToTalk(ptt); calls().clear();
    }
    // Small chat, nobody touches the mouse: the line to write on stays, the controls come when asked for.
    if (driver && popups(w).isEmpty() && w->property("playerOpen").toBool() && Session::instance()->active()) {
        const auto check = [&](bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "DEAD", what); dead += !ok; };
        const QString mode = Settings::instance()->chatMode(); const bool wasFull = App::instance()->fullscreen();
        Settings::instance()->setChatMode("float"); App::instance()->setFullscreen(true); driver->setProperty("quiet", true);
        auto* bar = qvariant_cast<QQuickItem*>(w->property("controls"));
        const auto folded = [&] { return bar->property("folded").toBool(); };
        const auto sceneAt = [&](double x, double y) { return bar->mapToScene({x, y}).toPoint(); };
        const QPoint film(w->width() / 2, w->height() / 2), line = sceneAt(130, bar->height() - 26);
        const auto away = [&] { QTest::mouseMove(w, film); QMetaObject::invokeMethod(w, "rest"); return QTest::qWaitFor(folded, 4500); };
        const auto arrow = [&] { QQuickItem* a = nullptr; walk(root, [&](QQuickItem* i) { if (labelOf(i) == "Show the controls") a = i; }); return a; };
        const bool went = away();
        if (!went) for (const char* p : {"canHide", "wanted", "awake", "chrome", "sheetOpen", "framed", "cinema", "playerOpen"}) printf("     %s %s\n", p, qPrintable(w->property(p).toString()));
        if (!went) for (const char* p : {"busy", "talk", "shown", "overLine"}) printf("     bar %s %s\n", p, qPrintable(bar->property(p).toString()));
        check(went, "the controls fold away");
        QTest::qWait(100);
        QTest::mouseMove(w, film + QPoint(80, 40)); QTest::qWait(350);
        check(folded(), "moving over the film does not bring them");
        QTest::mouseMove(w, line); QTest::qWait(60); QTest::mouseMove(w, line + QPoint(9, 2)); QTest::qWait(400);
        check(folded(), "nor does the line itself");
        QTest::mouseClick(w, Qt::LeftButton, {}, line); QTest::qWait(60);
        calls().clear(); for (char c : QByteArray("hey k")) QTest::keyClick(w, c); QTest::keyClick(w, Qt::Key_Return); QTest::qWait(60);
        check(folded() && calls().contains("send") && !calls().contains("toggle"), "a click on the line and typing, without the controls");
        QTest::mouseMove(w, film); QTest::qWait(60);
        QTest::mouseMove(w, QPoint(line.x(), w->height() - 40)); QTest::mouseMove(w, QPoint(line.x(), w->height() - 2)); QTest::qWait(300);
        check(!folded(), "the bottom edge under the line brings them");
        check(away(), "and they go again");
        QTest::mouseMove(w, QPoint(w->width() - 200, w->height() - 40)); QTest::qWait(300);
        check(!folded(), "the bottom beside the line brings them");
        away(); QTest::qWait(100);
        QTest::mouseMove(w, QPoint(w->width() - 200, w->height() - 40)); QTest::qWait(20); QTest::mouseMove(w, film); QTest::qWait(300);
        check(folded(), "passing by does not");
        QQuickItem* a = arrow();
        const QPoint at = a ? sceneRect(a).center().toPoint() : QPoint();
        calls().clear(); QTest::mouseMove(w, at); QTest::mouseMove(w, at + QPoint(1, 1)); QTest::qWait(330);
        const bool rested = a && !folded();
        QTest::mouseClick(w, Qt::LeftButton, {}, at); QTest::qWait(60);
        check(rested, "resting on the arrow brings them");
        check(calls().isEmpty(), "a late click on the arrow presses nothing");
        away(); QTest::qWait(100);
        calls().clear(); QTest::mouseClick(w, Qt::LeftButton, {}, film); QTest::qWait(100);
        check(!folded() && !calls().contains("toggle"), "one click on the film brings them");
        driver->setProperty("quiet", false);
        App::instance()->setFullscreen(wasFull); Settings::instance()->setChatMode(mode); QTest::qWait(300);
        QMetaObject::invokeMethod(w, "rest");
    }
    qApp->setProperty("realFullscreen", false);
    // Shortcuts only count on the plain player.
    if (popups(w).isEmpty() && w->property("playerOpen").toBool()) {
        const QStringList keys{"Space", "K", "Left", "Right", "Ctrl+Left", "Ctrl+Right", "J", "Shift+Left", "Shift+Right", "Up", "Down", "Ctrl+Up", "Ctrl+Down", "M", "Home", "N", ".", ",", "[", "]",
            "Backspace", "S", "D", "A", "I", "Ctrl+S", "L", "C", "Return", "T", "R", "F", "F11", "Alt+Return", "F1", "Ctrl+O", "Ctrl+U", "Ctrl+,", "5", "0"};
        for (const QString& k : keys) {
            const QKeyCombination c = QKeySequence(k)[0];
            const QString was = picture(); calls().clear();
            const auto settings = Settings::instance()->metaObject(); QVariantList v0;
            for (int p = 0; p < settings->propertyCount(); ++p) v0 << settings->property(p).read(Settings::instance());
            QMetaObject::invokeMethod(w, "rest"); QTest::qWait(10);
            QQuickItem* f0 = w->activeFocusItem();
            QTest::keyClick(w, c.key(), c.keyboardModifiers()); QTest::qWait(80);
            bool did = !calls().isEmpty() || picture() != was || w->activeFocusItem() != f0;
            for (int p = 0; p < settings->propertyCount(); ++p) if (settings->property(p).read(Settings::instance()) != v0[p]) { did = true; settings->property(p).write(Settings::instance(), v0[p]); }
            printf("%s key %s%s\n", did ? "ok  " : "DEAD", qPrintable(k), calls().isEmpty() ? "" : qPrintable(" -> " + calls().join(' ')));
            if (!did) ++dead;
            if (w->activeFocusItem() != f0) { QTest::keyClick(w, Qt::Key_Escape); QTest::qWait(60); }
            restore();
        }
    }
    errors.removeDuplicates();
    printf("SUMMARY pressed %d, dead %d, errors %d\n", pressed, dead, int(errors.size()));
    for (const QString& e : errors) printf("ERROR %s\n", qPrintable(e.left(220)));
    fflush(stdout);
    return dead || !errors.isEmpty();
}
