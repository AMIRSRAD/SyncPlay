#include "OldInvite.h"

#include <QCoreApplication>
#include <QUrl>

#include "PublicAddress.h"
#include "Settings.h"

namespace {
constexpr int kSayAfter = 500;     // ms; until then nobody notices that it takes time
constexpr int kGiveUpAfter = 15000;

QString tr(const char* text) { return QCoreApplication::translate("OldInvite", text); }

QString linkTo(const std::string& code, const std::string& url) {
    return QStringLiteral("syncplay://join?code=") + QString::fromLatin1(QUrl::toPercentEncoding(QString::fromStdString(code))) +
           QStringLiteral("&url=") + QString::fromLatin1(QUrl::toPercentEncoding(QString::fromStdString(url)));
}
std::string urlOf(const std::string& address, int port) {
    const bool v6 = address.find(':') != std::string::npos;
    return "ws://" + (v6 ? "[" + address + "]" : address) + ":" + std::to_string(port);
}
bool reachable(const std::string& address) {
    return address.find(':') != std::string::npos || IsPublicIPv4(address);
}
bool stillAsking(const PortMappingStatus& s) { return s.state == PortMappingStatus::State::Working; }
} // namespace

OldInvite::World& OldInvite::world() {
    static World real = [] {
        World w;
        if (Settings::testMode()) {
            w.askRouter = [](uint16_t, const std::vector<std::string>&) {};
            w.router = [] { return PortMappingStatus(); };
            w.lookUp = [] {};
            w.lookingUp = [] { return false; };
            w.address = [] { return std::string(); };
        } else {
            w.askRouter = RequestPortMapping;
            w.router = GetPortMappingStatus;
            w.lookUp = PublicAddress::lookUp;
            w.lookingUp = PublicAddress::lookingUp;
            w.address = PublicAddress::found;
        }
        return w;
    }();
    return real;
}

OldInvite::OldInvite(std::function<Room()> room, std::function<void()> takesLonger, std::function<void(Result)> done)
        : m_room(std::move(room)), m_takesLonger(std::move(takesLonger)), m_done(std::move(done)) {
    m_timer.setInterval(50);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { look(); });
}

OldInvite::Result OldInvite::best(const Room& room, const PortMappingStatus& router, const std::string& address) {
    using State = PortMappingStatus::State;
    const bool mapped = router.state == State::Mapped && router.internalPort == room.port;
    if (room.internet && mapped) {
        // The router's own word first: the web service sees the address of a VPN when one is on.
        const std::string& from = router.externalIp.empty() ? address : router.externalIp;
        if (reachable(from))
            return {linkTo(room.code, urlOf(from, router.externalPort ? router.externalPort : room.port)),
                    tr("Link copied. It works for friends anywhere."), "good"};
    }
    if (room.internet && !mapped && router.state != State::SharedAddress && reachable(address))
        return {linkTo(room.code, urlOf(address, room.port)),
                tr("Link copied, but first forward TCP port %1 to this PC in your router. Your router did not do it by itself. If you use a VPN, turn it off and copy the link again.")
                        .arg(room.port), "warn"};
    if (room.home.empty())
        return {{}, tr("There is no link, because this PC is not on a network. Connect it, then try again."), "bad"};
    const QString link = linkTo(room.code, room.home);
    if (!room.internet)
        return {link, tr("Link copied. It works only on your own network, because internet rooms are switched off in Settings."), "info"};
    if (router.state == State::SharedAddress)
        return {link, tr("Link copied. It works only on your own network, because your internet provider shares your address with others. Friends elsewhere need SyncPlay 2 and the room code."), "info"};
    return {link, tr("Link copied. It works only on your own network, because your internet address could not be found. Check your connection, then copy it again."), "warn"};
}

void OldInvite::start() {
    if (m_timer.isActive())
        return;
    const Room room = m_room();
    if (room.code.empty())
        return;
    const World& w = world();
    const PortMappingStatus now = w.router();
    const bool open = now.state == PortMappingStatus::State::Mapped && now.internalPort == room.port && !now.externalIp.empty();
    if (room.internet && !open) {
        w.askRouter(room.port, room.addresses);
        w.lookUp();
    }
    m_told = false;
    m_since.start();
    m_timer.start();
    look();
}

void OldInvite::look() {
    const Room room = m_room();
    if (room.code.empty()) {
        stop(); // the room was closed meanwhile
        return;
    }
    const World& w = world();
    const PortMappingStatus router = w.router();
    const bool open = router.state == PortMappingStatus::State::Mapped && !router.externalIp.empty();
    const bool waiting = room.internet && !open &&
                         (stillAsking(router) || (router.state != PortMappingStatus::State::SharedAddress && w.lookingUp()));
    if (waiting && m_since.elapsed() < kGiveUpAfter) {
        if (m_since.elapsed() >= kSayAfter && !std::exchange(m_told, true))
            m_takesLonger();
        return;
    }
    stop();
    m_done(best(room, router, w.address()));
}
