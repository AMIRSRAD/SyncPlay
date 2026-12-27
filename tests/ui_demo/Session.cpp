// STUB: replaced by the owner of this file.
#include "calls.h"
#include "Session.h"

#include "ChatModel.h"
#include "PeerModel.h"

static bool demo() { return qEnvironmentVariableIntValue("SYNCPLAY_DEMO") % 4 != 0; }
// SYNCPLAY_ROOM="guest missing knock count long off-line": other states of the room, to look at.
static bool is(const char* word) { static const QStringList w = qEnvironmentVariable("SYNCPLAY_ROOM").split(' '); return w.contains(QLatin1String(word)); }
static QString film() { return is("long") ? QStringLiteral("The Extraordinarily Long Title of a Film Nobody Can Remember, Part Two: The Return (2019) [1080p]") : QStringLiteral("The Last Lighthouse"); }
struct Session::Private {
    ChatModel chat; PeerModel peers;
};
Session::Session(QObject* parent) : QObject(parent), d(new Private) {
    if (qEnvironmentVariableIntValue("SYNCPLAY_DEMO") == 4) m_lastRoom = {{"name", "Friday film"}, {"title", "The Last Lighthouse"}, {"minutesLeft", 7}};
    if (demo()) m_inviteLink1x = QStringLiteral("syncplay://join?code=K7M2QX4P&url=ws%3A%2F%2F192.168.1.20%3A49153");
    if (is("knock")) m_knocks = {QVariantMap{{"pid", "1"}, {"name", is("long") ? "Maximiliana-Alexandrina from the third floor, the one with the dog" : "Kian"}}};
    connect(this, &Session::lastRoomAnswered, this, [] { called("lastRoomAnswered"); });
    connect(this, &Session::knockAnswered, this, [] { called("knockAnswered"); });
}
Session::~Session() = default;
Session* Session::instance() { static auto* s = new Session; return s; }
Session* Session::create(QQmlEngine*, QJSEngine*) { auto* s = instance(); QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership); return s; }
QString Session::state() const { return is("offline") ? QStringLiteral("reconnecting") : demo() ? QStringLiteral("together") : QStringLiteral("off"); }
bool Session::active() const { return demo(); }
bool Session::isHost() const { return demo() && !is("guest"); }
QString Session::code() const { return demo() ? QStringLiteral("K7M2-QX4P") : QString(); }
QString Session::inviteLink() const { return demo() ? QStringLiteral("syncplay://join?code=K7M2QX4P&v=2") : QString(); }
QString Session::roomName() const { return !demo() ? QString() : is("long") ? QStringLiteral("Maximiliana-Alexandrina's Friday film evening with everybody") : QStringLiteral("Friday film"); }
QString Session::error() const { return is("error") ? QStringLiteral("Your two networks do not let you connect directly. Ask the host to send an invite link instead of the code, or use the same Wi-Fi.") : QString(); }
QString Session::statusText() const { return is("offline") ? QStringLiteral("Reconnecting to Sara") : demo() ? QStringLiteral("3 watching, in sync") : QString(); }
QVariantList Session::reach() const { if (!demo()) return {}; return { QVariantMap{{"kind","lan"},{"state","ready"},{"text","Same network"}}, QVariantMap{{"kind","internet"},{"state","ready"},{"text","Friends anywhere can join"}} }; }
QString Session::via() const { return {}; }
bool Session::encrypted() const { return demo(); }
PeerModel* Session::peers() const { return &d->peers; }
int Session::peopleCount() const { return demo() ? 3 : 1; }
ChatModel* Session::chat() const { return &d->chat; }
QString Session::syncState() const { return demo() ? QStringLiteral("synced") : QStringLiteral("none"); }
double Session::driftMs() const { return {}; }
bool Session::canControl() const { return true; }
QString Session::fileState() const { return is("missing") ? QStringLiteral("missing") : is("different") ? QStringLiteral("different") : demo() ? QStringLiteral("same") : QStringLiteral("none"); }
QString Session::hostMediaTitle() const { return is("guest") ? film() : QString(); }
bool Session::canWatchHostFile() const { return is("guest") && is("missing"); }
bool Session::ready() const { return {}; }
void Session::setReady(bool on)  { called(__func__); }
bool Session::everyoneReady() const { return {}; }
int Session::countdown() const { return is("count") ? 3 : 0; }
QVariantList Session::nearbyRooms() const { if (!demo()) return {}; return { QVariantMap{{"name","Sara's room"},{"title","The Long Field"},{"people",2},{"address","demo"}} }; }
bool Session::lookingNearby() const { return {}; }
void Session::setLookingNearby(bool on)  { called(__func__); }
QVariantList Session::networkInterfaces() const { return {}; }
void Session::host()  { called(__func__); }
void Session::newCode()  { called(__func__); }
void Session::join(const QString& text)  { called(__func__); }
QVariantMap Session::inspect(const QString& text) const { return {}; }
void Session::joinNearby(const QString& address, const QString& code)  { called(__func__); }
void Session::leave()  { called(__func__); }
void Session::copyInvite()  { called(__func__); }
void Session::startTogether()  { called(__func__); }
void Session::watchHostFile()  { called(__func__); }
void Session::react(const QString& emoji)  { called(__func__); emit reactionShown(emoji, QStringLiteral("You")); }
void Session::removePeer(int id)  { called(__func__); }
void Session::acceptStream(const QString& url)  { called(__func__); }
void Session::resync()  { called(__func__); }
void Session::retryInternet()  { called(__func__); }
void Session::shutdown(int waitMs)  { called(__func__); }
