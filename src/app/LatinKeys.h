#pragma once

#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWindow>

QT_BEGIN_NAMESPACE
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
                                               const QString& text, bool autorep, ushort count);
QT_END_NAMESPACE

// With a Persian, Russian or Greek keyboard the K key writes another letter, and Qt then finds no
// shortcut for it. What nobody wanted is tried once more as the Latin letter of the same key.
class LatinKeys : public QObject {
public:
    explicit LatinKeys(QQuickWindow* w) : QObject(w), m_window(w) { w->installEventFilter(this); }

    static int latin(quint32 virtualKey) {
        if ((virtualKey >= 'A' && virtualKey <= 'Z') || (virtualKey >= '0' && virtualKey <= '9'))
            return int(virtualKey); // the same numbers as Qt::Key
        switch (virtualKey) {
        case 0xBC: return Qt::Key_Comma;
        case 0xBE: return Qt::Key_Period;
        case 0xDB: return Qt::Key_BracketLeft;
        case 0xDD: return Qt::Key_BracketRight;
        default: return 0;
        }
    }

protected:
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() != QEvent::KeyPress)
            return QObject::eventFilter(o, e);
        const auto* k = static_cast<QKeyEvent*>(e);
        const int key = latin(k->nativeVirtualKey());
        if (!key || k->key() < 0x370 || k->key() >= Qt::Key_Escape) // Latin letters are fine as they are
            return false;
        const QQuickItem* focus = m_window->activeFocusItem();
        const bool writing = focus && focus->property("cursorPosition").isValid() && !focus->property("readOnly").toBool();
        if (writing && !(k->modifiers() & (Qt::ControlModifier | Qt::AltModifier)))
            return false;
        return qt_sendShortcutOverrideEvent(m_window, k->timestamp(), key, k->modifiers(), {}, k->isAutoRepeat(), 1);
    }

private:
    QQuickWindow* m_window;
};
