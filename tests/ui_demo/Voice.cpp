// STUB: replaced by the owner of this file.
#include "calls.h"
#include "Voice.h"

static bool demo() { return qEnvironmentVariableIntValue("SYNCPLAY_DEMO") % 4 != 0; }
struct Voice::Private {
    bool on = qEnvironmentVariableIntValue("SYNCPLAY_DEMO") == 2, muted = false;
};
Voice::Voice(QObject* parent) : QObject(parent), d(new Private) { if (qEnvironmentVariableIsSet("SYNCPLAY_TROUBLE")) m_problem = QStringLiteral("Windows does not let SyncPlay use the microphone. You can still hear the others."); }
Voice::~Voice() = default;
Voice* Voice::instance() { static auto* s = new Voice; return s; }
Voice* Voice::create(QQmlEngine*, QJSEngine*) { auto* s = instance(); QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership); return s; }
bool Voice::available() const { return demo(); }
QString Voice::why() const { return demo() ? QString() : QStringLiteral("Talking works once a friend is in the room"); }
bool Voice::active() const { return d->on; }
bool Voice::someoneCalling() const { return {}; }
bool Voice::muted() const { return d->muted; }
void Voice::setMuted(bool on) { called(__func__); d->muted = on; emit changed(); }
bool Voice::talking() const { return d->on && !d->muted; }
double Voice::level() const { return .4; }
QVariantList Voice::microphones() const { return {}; }
bool Voice::testing() const { return {}; }
void Voice::setTesting(bool on)  { called(__func__); }
void Voice::start() { called(__func__); d->on = true; emit changed(); }
void Voice::stop() { called(__func__); d->on = false; emit changed(); }
void Voice::pushToTalk(bool held)  { called(held ? "pushToTalk 1" : "pushToTalk 0"); }
