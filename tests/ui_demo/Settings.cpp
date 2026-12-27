// STUB: keeps values in memory only. Replaced by the owner of this file.
#include "Settings.h"

#include <QDir>
#include <QJSEngine>
#include <QStandardPaths>

Settings::Settings(QObject* parent) : QObject(parent) {}
Settings* Settings::instance() { static auto* s = new Settings; return s; }
Settings* Settings::create(QQmlEngine*, QJSEngine*) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}
#define X(type, name, setter, def) \
    void Settings::setter(const type& value) { if (m_##name == value) return; m_##name = value; emit name##Changed(); scheduleSave(); }
SYNCPLAY_SETTINGS(X)
#undef X
void Settings::load() {}
void Settings::save() {}
void Settings::scheduleSave() {}
void Settings::resetPicture() {}
void Settings::resetSubtitleStyle() {}
QString Settings::defaultNickname() { return {}; }
bool Settings::testMode() { return qEnvironmentVariableIntValue("SYNCPLAY_TEST") != 0; }
QString Settings::dataDir() {
    QString dir = qEnvironmentVariable("SYNCPLAY_DATA_DIR");
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/SyncPlay2";
    QDir().mkpath(dir);
    return dir;
}
void Settings::clearAccent() { setAccent(QColor()); }
