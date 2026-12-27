#include "Fonts.h"

#include <QFontDatabase>

Fonts::Fonts(QObject* parent) : QObject(parent) {
    // None of the theme fonts has Persian or Arabic letters.
    load({"Vazirmatn-Regular", "Vazirmatn-SemiBold", "Vazirmatn-Bold"});
    QFontDatabase::setApplicationFallbackFontFamilies(QChar::Script_Arabic, {"Vazirmatn"});
}

void Fonts::load(const QStringList& names) {
    for (const QString& name : names) {
        if (m_loaded.contains(name))
            continue;
        m_loaded.insert(name);
        if (QFontDatabase::addApplicationFont(":/qt/qml/SyncPlay/qml/fonts/" + name + ".ttf") < 0)
            qWarning("Font %s could not be loaded", qPrintable(name));
    }
}
