#include "Settings.h"

#include <QDir>
#include <QFile>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QThreadPool>
#include <cmath>
#include <windows.h>
#include <lm.h>

#include "Secrets.h"

#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "advapi32.lib")

namespace {
const char* kFile = "/settings.json";
const char* kBackup = "/settings.backup.json";

QMutex g_fileMutex; // one writer at a time: the worker or save()

// Settings the worker could not write: the disk is full, or a virus scanner holds the file.
QMutex g_failedMutex;
QSet<QString> g_failed;

QThreadPool& writer() {
    static auto* pool = [] { auto* p = new QThreadPool; p->setMaxThreadCount(1); return p; }();
    return *pool;
}

// --- Range checks -----------------------------------------------------------------------------
struct Range { double min, max; };
const QHash<QByteArray, Range>& ranges() {
    static const QHash<QByteArray, Range> r{
        {"glassStrength", {.3, .95}}, {"uiScale", {.7, 2}}, {"chatWidth", {260, 900}}, {"chatTextSize", {11, 32}},
        {"volume", {0, 130}}, {"speed", {.25, 4}}, {"seekStep", {1, 120}},
        {"brightness", {-100, 100}}, {"contrast", {-100, 100}}, {"saturation", {-100, 100}}, {"gamma", {-100, 100}},
        {"hue", {-100, 100}}, {"toneMappingParam", {0, 1}}, {"targetPeak", {0, 10000}},
        {"subSize", {8, 120}}, {"subOpacity", {0, 1}}, {"subBorder", {0, 12}}, {"subShadow", {0, 12}},
        {"subSpacing", {-10, 20}}, {"subPosition", {0, 150}}, {"subMarginX", {0, 300}}, {"subMarginY", {0, 600}},
        {"subAlignX", {0, 2}}, {"subAlignY", {0, 2}}, {"port", {1, 65535}},
        {"voiceVolume", {0, 200}}, {"voiceThreshold", {0, 1}}};
    return r;
}

const QHash<QByteArray, QSet<QString>>& choices() {
    static const QHash<QByteArray, QSet<QString>> c{
        {"chatMode", {"side", "float", "hidden"}},
        {"chatModeFullscreen", {"same", "side", "float", "hidden"}},
        {"repeatMode", {"off", "one", "all"}},
        {"streamQuality", {"best", "2160", "1440", "1080", "720", "480", "audio"}},
        {"videoQuality", {"auto", "high", "fast"}},
        {"toneMapping", {"auto", "clip", "linear", "gamma", "reinhard", "hable", "mobius", "bt.2390", "spline",
                         "bt.2446a", "st2094-40", "st2094-10"}}};
    return c;
}

QString shortened(QString s, int maxBytes) {
    s.remove(QChar(0));
    while (s.toUtf8().size() > maxBytes) // whole characters only
        s.chop(s.size() > 1 && s.back().isLowSurrogate() ? 2 : 1);
    return s;
}

double clampValue(const char* key, double v, double def) {
    if (!std::isfinite(v))
        return def;
    const auto it = ranges().constFind(key);
    return it == ranges().constEnd() ? v : std::clamp(v, it->min, it->max);
}
int clampValue(const char* key, int v, int def) { return int(clampValue(key, double(v), double(def))); }
bool clampValue(const char*, bool v, bool) { return v; }
QColor clampValue(const char*, const QColor& v, const QColor&) { return v.isValid() ? v.toRgb() : QColor(); }

QString clampValue(const char* key, const QString& v, const QString& def) {
    if (const auto it = choices().constFind(key); it != choices().constEnd())
        return it->contains(v) ? v : def;
    const QByteArray k(key);
    // 64 bytes is what 1.x peers accept for a name and a room password.
    if (k == "nickname" && v.trimmed().isEmpty())
        return def;
    if (k == "nickname" || k == "roomPassword")
        return shortened(v, 64);
    if (k == "openSubsLanguages") {
        QStringList codes;
        for (const QString& part : v.split(',', Qt::SkipEmptyParts)) {
            const QString code = part.trimmed().toLower();
            if (code.size() >= 2 && code.size() <= 7 && !codes.contains(code) &&
                std::all_of(code.begin(), code.end(), [](QChar c) { return c == '-' || (c >= 'a' && c <= 'z'); }))
                codes << code;
        }
        return codes.isEmpty() ? def : codes.join(',');
    }
    return shortened(v, 4096);
}

QStringList clampValue(const char*, const QStringList& v, const QStringList&) {
    QStringList out;
    for (const QString& s : v)
        if (!s.isEmpty() && s.size() < 32768 && !out.contains(s) && out.size() < 32)
            out << s;
    return out;
}

// --- JSON ---------------------------------------------------------------------------------------
bool isSecret(const char* key) {
    return !qstrcmp(key, "openSubsApiKey") || !qstrcmp(key, "roomPassword") || !qstrcmp(key, "roomCode");
}

QJsonValue toJson(const char*, bool v) { return v; }
QJsonValue toJson(const char*, int v) { return v; }
QJsonValue toJson(const char*, double v) { return v; }
QJsonValue toJson(const char* key, const QString& v) { return isSecret(key) ? Secrets::protect(v) : v; }
QJsonValue toJson(const char*, const QColor& v) { return v.isValid() ? v.name(QColor::HexArgb) : QString(); }
QJsonValue toJson(const char*, const QStringList& v) { return QJsonArray::fromStringList(v); }

// False when the type is wrong: the caller keeps what it has.
bool fromJson(const char*, const QJsonValue& j, bool& v) { return j.isBool() && (v = j.toBool(), true); }
bool fromJson(const char*, const QJsonValue& j, int& v) {
    if (!j.isDouble() || std::abs(j.toDouble()) > 1e9)
        return false;
    v = int(std::lround(j.toDouble()));
    return true;
}
bool fromJson(const char*, const QJsonValue& j, double& v) { return j.isDouble() && (v = j.toDouble(), true); }
bool fromJson(const char* key, const QJsonValue& j, QString& v) {
    if (!j.isString())
        return false;
    v = isSecret(key) ? Secrets::unprotect(j.toString()) : j.toString();
    return true;
}
bool fromJson(const char*, const QJsonValue& j, QColor& v) {
    return j.isString() && (v = QColor::fromString(j.toString()), true);
}
bool fromJson(const char*, const QJsonValue& j, QStringList& v) {
    if (!j.isArray())
        return false;
    v.clear();
    for (const QJsonValue& item : j.toArray())
        if (item.isString())
            v << item.toString();
    return true;
}

// Empty and ok=false when the file is there but unreadable or damaged.
QJsonObject readFile(const QString& path, bool* ok = nullptr, qint64 maxBytes = 4 << 20) {
    QFile f(path);
    if (ok)
        *ok = !f.exists();
    if (!f.open(QIODevice::ReadOnly) || f.size() > maxBytes)
        return {};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (ok)
        *ok = doc.isObject();
    return doc.object();
}

bool writeFile(const QString& path, const QJsonObject& o) {
    QSaveFile f(path); // temp file, then an atomic replace
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}

// Only the changes go in, so whatever else the file holds survives.
bool mergeIntoFile(const QString& dir, const QJsonObject& changes) {
    QMutexLocker lock(&g_fileMutex);
    bool ok = false;
    QJsonObject file = readFile(dir + kFile, &ok);
    if (!ok) {
        // Held by another program just now, or damaged? Only a damaged one may be replaced.
        if (QFile f(dir + kFile); f.exists() && !f.open(QIODevice::ReadOnly))
            return false;
        file = readFile(dir + kBackup);
    }
    const QJsonObject before = file;
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        if (it->isNull())
            file.remove(it.key());
        else
            file[it.key()] = it.value();
    }
    if (!file.contains("version"))
        file["version"] = 2;
    return (ok && file == before) || writeFile(dir + kFile, file);
}
} // namespace

Settings::Settings(QObject* parent) : QObject(parent) {
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(1000);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] {
        // Flushing to a sleepy disk can take a while, so not here.
        writer().start([this, dir = dataDir(), changes = std::exchange(m_pending, {})] {
            if (mergeIntoFile(dir, changes))
                return;
            {
                QMutexLocker lock(&g_failedMutex);
                for (const QString& name : changes.keys())
                    g_failed.insert(name);
            }
            QMetaObject::invokeMethod(this, &Settings::retrySave, Qt::QueuedConnection);
        });
    });
}

Settings* Settings::instance() {
    static auto* s = new Settings;
    return s;
}

Settings* Settings::create(QQmlEngine*, QJSEngine*) {
    QJSEngine::setObjectOwnership(instance(), QJSEngine::CppOwnership);
    return instance();
}

#define X(type, name, setter, def)                                             \
    void Settings::setter(const type& value) {                                 \
        const type standard = def;                                             \
        const type v = clampValue(#name, value, standard);                     \
        if (m_##name == v)                                                     \
            return;                                                            \
        m_##name = v;                                                          \
        m_pending[QLatin1String(#name)] = v == standard ? QJsonValue() : toJson(#name, v); \
        scheduleSave();                                                        \
        emit name##Changed();                                                  \
    }
SYNCPLAY_SETTINGS(X)
#undef X

void Settings::scheduleSave() { m_saveTimer.start(); }

void Settings::retrySave() {
    QTimer::singleShot(5000, this, [this] {
        takeBackFailed();
        if (!m_pending.isEmpty() && !m_saveTimer.isActive())
            scheduleSave();
    });
}

// With today's values: what failed may be older than something that was written since.
void Settings::takeBackFailed() {
    QSet<QString> names;
    {
        QMutexLocker lock(&g_failedMutex);
        names.swap(g_failed);
    }
    if (names.isEmpty())
        return;
#define X(type, name, setter, def)                                             \
    if (names.contains(QStringLiteral(#name)))                                 \
        m_pending[QLatin1String(#name)] = m_##name == type(def) ? QJsonValue() : toJson(#name, m_##name);
    SYNCPLAY_SETTINGS(X)
#undef X
}

void Settings::apply(const QJsonObject& file) {
#define X(type, name, setter, def)                                             \
    if (const QJsonValue j = file.value(QLatin1String(#name)); !j.isUndefined()) { \
        type v = def;                                                          \
        if (fromJson(#name, j, v)) {                                           \
            v = clampValue(#name, v, type(def));                               \
            if (m_##name != v) {                                               \
                m_##name = v;                                                  \
                emit name##Changed();                                          \
            }                                                                  \
        }                                                                      \
    }
    SYNCPLAY_SETTINGS(X)
#undef X
}

void Settings::load() {
    const QString dir = dataDir();
    bool ok = false;
    QJsonObject file = readFile(dir + kFile, &ok);
    const bool firstRun = ok && file.isEmpty();
    if (!ok) {
        // Keep the damaged file for a look, and go on with the last good one.
        QFile::remove(dir + "/settings.damaged.json");
        QFile::rename(dir + kFile, dir + "/settings.damaged.json");
        file = readFile(dir + kBackup);
        if (!file.isEmpty())
            writeFile(dir + kFile, file);
    } else if (!firstRun) {
        writer().start([dir, file] {
            QMutexLocker lock(&g_fileMutex);
            if (readFile(dir + kBackup) != file)
                writeFile(dir + kBackup, file);
        });
    }
    apply(file);
    if (firstRun && !m_importedFromV1)
        if (const QJsonObject v1 = v1Config(); !v1.isEmpty())
            importV1(v1);
}

void Settings::save() {
    m_saveTimer.stop();
    writer().waitForDone();
    takeBackFailed();
    if (m_pending.isEmpty())
        return;
    if (mergeIntoFile(dataDir(), m_pending))
        m_pending = {};
    else
        retrySave();
}

void Settings::importV1(const QJsonObject& v1) {
    const auto text = [&](const char* key, auto setter) {
        if (const auto v = v1.value(QLatin1String(key)); v.isString() && !v.toString().isEmpty())
            (this->*setter)(v.toString());
    };
    const auto number = [&](const char* key, auto setter) {
        if (const auto v = v1.value(QLatin1String(key)); v.isDouble())
            (this->*setter)(v.toDouble());
    };
    const auto flag = [&](const char* key, auto setter) {
        if (const auto v = v1.value(QLatin1String(key)); v.isBool())
            (this->*setter)(v.toBool());
    };
    const auto colour = [&](const char* key) {
        const QJsonArray c = v1.value(QLatin1String(key)).toArray();
        if (c.size() != 3 || !c[0].isDouble() || !c[1].isDouble() || !c[2].isDouble())
            return QColor();
        const auto part = [&](int i) { return float(std::clamp(c[i].toDouble(), 0., 1.)); };
        return QColor::fromRgbF(part(0), part(1), part(2));
    };
    text("nickname", &Settings::setNickname);
    number("volume", &Settings::setVolume);
    number("speed", &Settings::setSpeed);

    // On in 1.x unless switched off, also in files older than the switch.
    setAccentFromVideo(v1.value("dynamicAccent").toBool(true));
    if (const QColor c = colour("accentColor"); c.isValid() && c.rgb() != qRgb(102, 148, 250)) // 1.x's own blue: nobody chose it
        setAccent(c);
    static const QStringList curves{"auto", "clip", "linear", "gamma", "reinhard", "hable", "mobius", "bt.2390"};
    setToneMapping(curves.value(v1.value("videoToneMapping").toInt(), "auto"));
    number("videoToneMappingParam", &Settings::setToneMappingParam);

    text("subtitleFont", &Settings::setSubFont);
    number("subtitleFontSize", &Settings::setSubSize);
    number("subtitleBorderSize", &Settings::setSubBorder);
    number("subtitleShadowOffset", &Settings::setSubShadow);
    number("subtitleSpacing", &Settings::setSubSpacing);
    number("subtitlePos", &Settings::setSubPosition);
    flag("subtitleBold", &Settings::setSubBold);
    flag("subtitleItalic", &Settings::setSubItalic);
    flag("subtitlesEnabled", &Settings::setSubtitlesOn);
    if (const QColor c = colour("subtitleColor"); c.isValid())
        setSubColor(c);
    // Not taken over: picture sliders, target peak, shaders, subtitle opacity, margins and
    // alignment. They never did anything in 1.x, so a value left there would now change the
    // picture for no reason the user can see.

    text("sessionPassword", &Settings::setRoomPassword);
    text("preferredInterface", &Settings::setNetworkInterface);
    flag("allowGuestControl", &Settings::setGuestsCanControl);
    flag("useSystemProxy", &Settings::setUseSystemProxy);
    // 0 and other nonsense meant "default" in 1.x.
    if (const double port = v1.value("signalingPort").toDouble(); port >= 1 && port <= 65535)
        setPort(int(port));
    number("voiceVolume", &Settings::setVoiceVolume);
    number("voiceInputThreshold", &Settings::setVoiceThreshold);
    text("openSubsApiKey", &Settings::setOpenSubsApiKey);
    text("openSubsLangs", &Settings::setOpenSubsLanguages);
    flag("fileLoggingEnabled", &Settings::setFileLogging);
    setImportedFromV1(true);
}

void Settings::clearAccent() { setAccent(QColor()); }

void Settings::resetPicture() {
    setBrightness(0); setContrast(0); setSaturation(0); setGamma(0); setHue(0);
    setToneMapping(QStringLiteral("auto")); setToneMappingParam(0); setTargetPeak(0); setShaders({});
}

void Settings::resetSubtitleStyle() {
    setSubFont({}); setSubSize(36); setSubColor(QColor(255, 255, 255)); setSubOpacity(1);
    setSubBorder(2); setSubShadow(1); setSubSpacing(0); setSubPosition(90); setSubMarginX(0); setSubMarginY(0);
    setSubAlignX(1); setSubAlignY(2); setSubBold(false); setSubItalic(false); setSubOverrideStyle(false);
}

QString Settings::firstName(const QString& displayName, const QString& account) {
    // "Amir Saberi", and "Saberi, Amir" as some companies write it.
    const QString name = displayName.contains(',') ? displayName.section(',', 1) : displayName;
    const QStringList words = name.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
    return shortened(words.isEmpty() ? account.trimmed() : words.first(), 64);
}

QString Settings::defaultNickname() {
    static const QString name = [] {
        wchar_t account[UNLEN + 1]{};
        DWORD size = DWORD(std::size(account));
        if (!GetUserNameW(account, &size))
            return QString();
        // The list of users on this PC, which answers at once. (Asking for the name in a company's
        // directory can take many seconds; there the account name has to do.)
        QString display;
        USER_INFO_10* info = nullptr;
        if (NetUserGetInfo(nullptr, account, 10, reinterpret_cast<LPBYTE*>(&info)) == NERR_Success && info)
            display = QString::fromWCharArray(info->usri10_full_name);
        if (info)
            NetApiBufferFree(info);
        return firstName(display, QString::fromWCharArray(account));
    }();
    return name;
}

bool Settings::testMode() { return qEnvironmentVariableIntValue("SYNCPLAY_TEST") != 0; }

QString Settings::dataDir() {
    static QString last;
    QString dir = qEnvironmentVariable("SYNCPLAY_DATA_DIR");
    if (dir.isEmpty() && testMode())
        dir = QDir::tempPath() + "/SyncPlay2-test";
    if (dir.isEmpty()) // the wide APPDATA variable: user names are Unicode
        dir = qEnvironmentVariable("APPDATA", QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)) + "/SyncPlay2";
    dir = QDir::fromNativeSeparators(dir);
    if (dir != last && QDir().mkpath(dir))
        last = dir;
    return dir;
}

QJsonObject Settings::v1Config() {
    QString dir = qEnvironmentVariable("SYNCPLAY_V1_DIR");
    if (dir.isEmpty()) {
        if (testMode() || qEnvironmentVariableIsSet("SYNCPLAY_DATA_DIR"))
            return {};
        dir = qEnvironmentVariable("APPDATA") + "/SyncPlay";
    }
    return readFile(dir + "/config.json");
}
