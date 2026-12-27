#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QSet>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

// Loads the fonts of a theme from the app's resources, each file once, when first needed.
class Fonts : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit Fonts(QObject* parent = nullptr);
    // names without folder and ending: ["Figtree-Regular", …]
    Q_INVOKABLE void load(const QStringList& names);

private:
    QSet<QString> m_loaded;
};
