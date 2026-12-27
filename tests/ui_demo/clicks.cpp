// Presses every visible button and every shortcut of the state chosen with --ui=, with events made
// inside the process (no real mouse, no focus). Reports buttons that change nothing and any QML error.
#include "clicks.h"

#include <QAccessible>
#include <QQuickItem>
#include <QtTest/QTest>
#include <qpa/qwindowsysteminterface.h>

#include "App.h"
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
    QStringList seen; const QStringList fine{"Minimise"}; int dead = 0, pressed = 0;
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
        QTest::mouseMove(w, at); QTest::qWait(20);
        const QString was = picture(); calls().clear(); QQuickItem* const focus = w->activeFocusItem();
        const auto settings = Settings::instance()->metaObject(); QVariantList v0;
        for (int p = 0; p < settings->propertyCount(); ++p) v0 << settings->property(p).read(Settings::instance());
        QTest::mouseClick(w, Qt::LeftButton, {}, at); QTest::qWait(90);
        bool did = !calls().isEmpty() || picture() != was || w->activeFocusItem() != focus;
        for (int p = 0; p < settings->propertyCount(); ++p) if (settings->property(p).read(Settings::instance()) != v0[p]) { did = true; settings->property(p).write(Settings::instance(), v0[p]); }
        printf("%s %s%s\n", did ? "ok  " : on || fine.contains(label) ? "same" : "DEAD", qPrintable(label), calls().isEmpty() ? "" : qPrintable(" -> " + calls().join(' ')));
        if (!did && !on && !fine.contains(label)) ++dead;
        restore();
    }
    // Space belongs to the film again after a click on the controls, also when the message box had the cursor.
    if (popups(w).isEmpty() && w->property("sideChat").toBool() && w->property("playerOpen").toBool()) {
        QWindowSystemInterface::handleFocusWindowChanged<QWindowSystemInterface::SynchronousDelivery>(w); // shortcuts need it; inside this process only
        QMetaObject::invokeMethod(w, "writeMessage"); QTest::qWait(60);
        calls().clear(); for (char c : QByteArray("hi there")) QTest::keyClick(w, c); QTest::keyClick(w, Qt::Key_Return); QTest::qWait(60);
        const bool sent = calls().contains("send") && !calls().contains("toggle");
        // An empty place on the bar, wherever the theme puts it.
        const auto* bar = qvariant_cast<QQuickItem*>(w->property("controls"));
        QTest::mouseClick(w, Qt::LeftButton, {}, bar->mapToScene({bar->width() / 2, bar->height() - 6}).toPoint()); QTest::qWait(60);
        calls().clear(); QTest::keyClick(w, Qt::Key_Space); QTest::qWait(60);
        const bool back = calls().contains("toggle");
        printf("%s typing a message, %s Space after a click on the bar\n", sent ? "ok  " : "DEAD", back ? "ok  " : "DEAD"); if (!back) qInfo("focus: %s", w->activeFocusItem() ? w->activeFocusItem()->metaObject()->className() : "nothing");
        dead += !sent + !back;
    }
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
