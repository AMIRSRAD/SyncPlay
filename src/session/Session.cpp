#include "Session.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <cmath>

#include <windows.h>
#include <dpapi.h>

#include "App.h"
#include "ChatModel.h"
#include "ChatText.h"
#include "MpvPlayer.h"
#include "OldInvite.h"
#include "PeerModel.h"
#include "Settings.h"
#include "core/logging.h"
#include "core/media_hash.h"
#include "core/net_proxy.h"
#include "network/room_code.h"
#include "sync/sync_session.h"

#pragma comment(lib, "crypt32.lib")

namespace {

constexpr qint64 kRoomReturns = 10 * 60 * 1000; // an interrupted room is offered again this long
constexpr int kLinger = 2000;                   // ticks after leaving, so goodbyes go out

QString qs(const std::string& s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
std::string ss(const QString& s) { return s.toStdString(); }

QString displayName(const std::string& name, const QString& fallback) {
    return ChatText::cleanLine(qs(name), ChatText::kMaxName, fallback);
}

// Names that say nothing about who it is.
bool namelessHost(const QString& name) {
    const QString n = name.trimmed().toCaseFolded();
    return n.isEmpty() || n == u"host" || n == u"guest" || n == u"user" || n == u"peer";
}

// Readable only by this Windows user: the file holds a room code.
QByteArray protect(const QByteArray& plain, bool encrypt) {
    DATA_BLOB in{DWORD(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))}, out{};
    const BOOL ok = encrypt ? CryptProtectData(&in, L"SyncPlay room", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)
                            : CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    if (!ok)
        return {};
    const QByteArray result(reinterpret_cast<const char*>(out.pbData), qsizetype(out.cbData));
    LocalFree(out.pbData);
    return result;
}

// A link another person wants me to play. Only things that are fetched over a network.
bool playableLink(const QString& link) {
    if (link.isEmpty() || link.size() > 2048)
        return false;
    const QUrl url(link, QUrl::TolerantMode);
    static const QStringList schemes{"http", "https", "rtmp", "rtmps", "rtsp", "rtsps", "mms", "srt", "udp", "rtp"};
    return url.isValid() && schemes.contains(url.scheme().toLower()) && !url.host().isEmpty();
}

// Older cores have fewer functions; use what is there.
template <class S>
void acceptInto(S& s, const std::string& id, const std::string& folder) {
    if constexpr (requires { s.acceptShare(id, folder); }) s.acceptShare(id, folder);
    else s.acceptShare(id);
}

} // namespace

struct Session::Private : ChatLink {
    Session* q;
    PeerModel peers;
    ChatModel chat;
    std::unique_ptr<SyncSession> core;
    QTimer tickTimer, slowTimer, countTimer, seekSayTimer, saveTimer;
    QElapsedTimer leftAt;
    QThreadPool worker; // hashing
    QThreadPool disk;   // the small room file; one thread, so writes and deletes stay in order

    // A whole code of SyncPlay 2: the only thing that also finds rooms on other networks.
    static bool wholeCode(const std::string& text) {
        const std::string code = NormalizeRoomCode(text);
        return code.size() == 8 && LooksLikeRoomCode(code);
    }
    enum class Want { Nothing, Host, Guest } want = Want::Nothing;
    bool everIn = false;    // the room was reached at least once
    bool ticking = false;   // inside core->tick()
    bool knocking = false;
    QString joinedWith;     // kept in memory only
    bool codeAlone = false; // joined with a code or password, no address
    QString password;       // of the room I opened; the setting counts for the next one
    QString worthKeeping;   // for Settings.lastJoin, once it has worked
    bool looking = false;

    // What the UI sees. refresh() works out a new one and announces the differences.
    struct View {
        QString state = QStringLiteral("off"), code, room, error, status, link, via, sync = QStringLiteral("none");
        QString fileState = QStringLiteral("none"), hostTitle;
        QVariantList reach;
        bool encrypted = false, control = true, canWatch = false, everyone = false;
        int people = 1;
        double drift = 0.0;
    } view;
    QString error;
    bool ready = false;
    int count = 0;
    QDateTime countEnd;
    bool countStarted = false;
    QVariantList nearby, interfaces;
    OldInvite oldInvite{[this] { return roomFor1x(); },
                        [] { toast(tr("Looking for a way in for friends elsewhere. This takes a few seconds."), "info"); },
                        [](const OldInvite::Result& r) {
                            if (!r.link.isEmpty())
                                App::instance()->copyText(r.link);
                            toast(r.text, r.kind);
                        }};
    std::vector<SyncSession::NearbyRoom> rooms;

    // People. A key stays with a person while they are in the room.
    struct Person { int id; QString name; bool host = false; bool holdsUp = false; };
    QHash<QString, Person> people;
    QStringList order;
    int nextId = 1;
    std::vector<SyncSession::RosterEntry> lastRoster;
    bool rosterKnown = false;
    QStringList speaking;
    QString waitingName;
    bool adjusting = false;

    // The film that is open here.
    struct Media { QString path, title, hash; qint64 size = 0; double duration = 0.0; bool stream = false; } media;
    int hashJob = 0;
    bool hashing = false;
    bool fresh = false;          // a new film nobody has been told about yet
    bool reloading = false, scrubbing = false, failed = false;
    bool wantHostCopy = false;   // watchHostFile() was asked for and is opening
    QString hostCopyPath;        // what the player calls it once open
    QString hostCopyFilm;        // and which film of the host that was
    QString sharedLink, offeredLink;
    QString hostFilm;            // to notice that the host opened something else
    QString toldPresence;
    QString pendingSeekWho;
    double pendingSeekTo = 0.0;
    QString lastAction;
    QElapsedTimer lastActionAt, lastReaction;
    QHash<QString, QPair<qint64, int>> reactionRate;

    explicit Private(Session* session) : q(session) {
        worker.setMaxThreadCount(2);
        disk.setMaxThreadCount(1);
        chat.setLink(this);
        tickTimer.setSingleShot(true);
        tickTimer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&tickTimer, &QTimer::timeout, q, [this] { tick(); });
        slowTimer.setInterval(500);
        QObject::connect(&slowTimer, &QTimer::timeout, q, [this] { updatePeople(); refresh(); });
        countTimer.setSingleShot(true);
        countTimer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&countTimer, &QTimer::timeout, q, [this] { countOn(); });
        seekSayTimer.setSingleShot(true);
        seekSayTimer.setInterval(300);
        QObject::connect(&seekSayTimer, &QTimer::timeout, q, [this] {
            say(pendingSeekWho, tr("%1 jumped to %2").arg(pendingSeekWho, App::formatTime(pendingSeekTo)));
        });
        saveTimer.setInterval(60000);
        QObject::connect(&saveTimer, &QTimer::timeout, q, [this] { rememberRoom(false); });
        QObject::connect(q, &Session::knockAnswered, q, [this](const QString& pid, bool allow) {
            if (core) core->answerKnock(ss(pid), allow);
            updateKnocks();
        });
        QObject::connect(q, &Session::lastRoomAnswered, q, [this](bool reopen) { answerLastRoom(reopen); });
        QObject::connect(q, &Session::invite1xAsked, q, [this] { copyInvite1x(); });
        QObject::connect(&chat, &ChatModel::messageArrived, q, [this](int row) {
            const auto m = [&](int role) { return chat.data(chat.index(row), role).toString(); };
            const QString kind = m(ChatModel::KindRole);
            App::instance()->notifyMessage(m(ChatModel::SenderRole), kind == u"file" ? m(ChatModel::FileNameRole)
                                                                      : kind == u"image" ? tr("Sent a picture") : m(ChatModel::TextRole));
        });
        wirePlayer();
        wireSettings();
    }
    static QString tr(const char* text) { return Session::tr(text); }

    bool active() const { return core && core->sessionActive(); }
    bool hosting() const { return active() && core->isHost(); }
    static MpvPlayer& player() { return *MpvPlayer::instance(); }
    static Settings& settings() { return *Settings::instance(); }
    static void toast(const QString& text, const char* kind) { App::instance()->toast(text, QString::fromLatin1(kind)); }

    // ------------------------------------------------------------ the core

    SyncSession& ensureCore() {
        if (core)
            return *core;
        core = std::make_unique<SyncSession>(MpvPlayer::instance());
        q->m_core = core.get();
        SyncSession::Events e;
        e.roster = [this] { peopleChanged(); };
        e.reach = [this] { stale = true; };
        e.nearby = [this] { updateNearby(); };
        e.knocks = [this] { updateKnocks(); };
        e.hostMedia = [this] { hostMediaChanged(); };
        e.chat = [this](const SyncSession::ChatMessage& m) {
            chat.receive({qs(m.id), qs(m.pid), qs(m.sender), qs(m.text), m.film, qs(m.replyId), qs(m.replySender),
                          qs(m.replyText), qs(m.imageShareId)});
        };
        e.chatReaction = [this](const std::string& id, const std::string& emoji, bool on, const std::string& pid) {
            chat.receiveReaction(qs(id), qs(emoji), on, qs(pid), nameOf(qs(pid)));
        };
        e.typing = [this](const std::string& pid, bool on) { chat.receiveTyping(qs(pid), nameOf(qs(pid)), on); };
        e.seen = [this](const std::string& pid, const std::string& id) { chat.receiveSeen(qs(pid), qs(id)); };
        e.reaction = [this](const std::string& pid, const std::string& emoji) { reactionCame(qs(pid), qs(emoji)); };
        e.action = [this](const std::string& name, const std::string& action, double value) {
            someoneActed(displayName(name, tr("Someone")), qs(action), value);
        };
        e.countdown = [this](double seconds) { countdownCame(seconds); };
        e.voice = [this](const std::string& pid, const std::vector<uint8_t>& frame) {
            emit q->voicePacket(qs(pid), QByteArray(reinterpret_cast<const char*>(frame.data()), qsizetype(frame.size())));
        };
        e.legacyCall = [this](bool on) { emit q->legacyCall(on); };
        e.legacyVoice = [this](const std::vector<uint8_t>& pcm) {
            emit q->legacyVoice(QByteArray(reinterpret_cast<const char*>(pcm.data()), qsizetype(pcm.size())));
        };
        e.waitingFor = [this](const std::string& name, int seconds) { waitingCame(qs(name), seconds); };
        core->setEvents(std::move(e));
        core->setOpenUrlCallback([this](const std::string& url) { linkOffered(qs(url)); });
        core->setStatusCallback([this] { stale = true; });
        core->setShareProgressCallback([this](const std::string& id, const std::string& name, const std::string& sender,
                                              const std::string& path, int64_t size, int64_t moved, bool outgoing, bool done,
                                              bool failed) {
            chat.receiveShare({qs(id), qs(name), qs(sender), qs(path), size, moved, outgoing, done, failed});
        });
        core->setWake([this] {
            QMetaObject::invokeMethod(q, [this] { if (core && !ticking) tick(); }, Qt::QueuedConnection);
        });
        applySettings();
        return *core;
    }

    bool stale = true;

    // The core is called only when it has something to do; without a room there is no timer at all.
    void tick() {
        if (!core || ticking)
            return;
        ticking = true;
        try {
            core->tick();
        } catch (const std::exception& e) {
            LogWarn("session") << "tick: " << e.what() << std::endl;
        }
        ticking = false;
        if (want != Want::Nothing && !core->sessionActive())
            ended();
        if (stale)
            refresh();
        plan();
    }
    void plan() {
        const bool lingering = leftAt.isValid() && leftAt.elapsed() < kLinger;
        if (!core || (!core->sessionActive() && !looking && !lingering)) {
            tickTimer.stop();
            slowTimer.stop();
            return;
        }
        tickTimer.start(std::clamp(core->msUntilTick(), 1, 1000));
        if (core->sessionActive() != slowTimer.isActive())
            core->sessionActive() ? slowTimer.start() : slowTimer.stop();
    }

    void applySettings() {
        if (!core)
            return;
        const auto& s = settings();
        core->setNickname(ss(s.nickname()));
        core->setSignalingPort(s.port());
        core->setSessionPassword(ss(s.roomPassword()));
        core->setSelectedInterfaceAddress(ss(addressOf(s.networkInterface())));
        core->setAllowGuestControl(s.guestsCanControl());
        core->setNetworkProxy(s.useSystemProxy() && !Settings::testMode() ? DetectSystemProxy() : std::string());
        applyOptions();
    }
    void applyOptions() {
        const auto& s = settings();
        SyncSession::SessionOptions o;
        o.internet = s.internetRooms();
        o.announceOnLan = s.announceOnLan();
        o.waitForEveryone = s.waitForEveryone();
        o.letGuestsStreamFile = s.letGuestsStreamFile();
        o.testMode = Settings::testMode();
        o.mediaTitle = ss(media.title);
        core->setOptions(o);
        stale = true;
    }
    void wireSettings() {
        const auto apply = [this] { applySettings(); if (active()) refresh(); };
        auto* s = Settings::instance();
        for (auto signal : {&Settings::nicknameChanged, &Settings::portChanged, &Settings::roomPasswordChanged,
                            &Settings::networkInterfaceChanged, &Settings::guestsCanControlChanged, &Settings::useSystemProxyChanged,
                            &Settings::internetRoomsChanged, &Settings::announceOnLanChanged, &Settings::waitForEveryoneChanged,
                            &Settings::letGuestsStreamFileChanged, &Settings::keepCodeChanged})
            QObject::connect(s, signal, q, apply);
        QObject::connect(s, &Settings::keepCodeChanged, q, [] {
            if (!settings().keepCode()) settings().setRoomCode({}); // switched on again: a fresh one
        });
        QObject::connect(s, &Settings::keepChatHistoryChanged, q, [this] {
            if (!settings().keepChatHistory())
                chat.closeHistory();
            else if (everIn)
                openHistory();
        });
    }
    // The setting holds the adapter's name (addresses change); an address works too.
    QString addressOf(const QString& chosen) {
        if (chosen.isEmpty())
            return {};
        for (const auto& v : listInterfaces())
            if (v.toMap()["name"].toString() == chosen || v.toMap()["address"].toString() == chosen)
                return v.toMap()["address"].toString();
        return {}; // that adapter is gone: automatic
    }
    QVariantList listInterfaces() {
        QVariantList out;
        const auto addresses = core->interfaceAddresses();
        const auto labels = core->interfaceLabels();
        for (size_t i = 0; i < addresses.size() && i < labels.size(); ++i) {
            const QString address = qs(addresses[i]);
            if (address.isEmpty())
                continue; // "automatic" is the UI's own first entry
            QString name = qs(labels[i]);
            if (const QString tail = QStringLiteral(" (%1)").arg(address); name.endsWith(tail))
                name.chop(tail.size());
            out.append(QVariantMap{{"name", name}, {"address", address}});
        }
        return out;
    }

    // ------------------------------------------------------------ starting and ending

    void begin(Want w) {
        ensureCore();
        if (want != Want::Nothing)
            finish(true);
        want = w;
        error.clear();
        everIn = knocking = false;
        rosterKnown = false;
        leftAt.invalidate();
        people.clear();
        order.clear();
        lastRoster.clear();
        PeerModel::forgetColors();
        waitingName.clear();
        toldPresence.clear();
        offeredLink.clear();
        hostFilm.clear();
        dropLastRoom();
        chat.beginRoom();
        applySettings();
    }
    void started() {
        identify(); // the film that is already open
        if (hosting() && player().hasMedia() && !player().loading())
            shareLink(); // a link opened before the room: for everybody who joins
        updatePeople();
        if (!core->sessionActive()) {
            ended();
            refresh();
        } else {
            refresh();
        }
        tick();
    }
    // The core gave up by itself: say why.
    void ended() {
        // The evening is over, nothing went wrong: like leaving, and the film stays open.
        if (everIn && core->lastErrorReason() == "closed") {
            const QString text = reasonText();
            // Its code died with it, so it is not offered again. A password works next time too.
            const std::string last = NormalizeRoomCode(SyncSession::parseJoinText(ss(settings().lastJoin())).code);
            if (LooksLikeRoomCode(last) && last == NormalizeRoomCode(ss(joinedWith)))
                settings().setLastJoin({});
            finish(true);
            error.clear();
            refresh();
            toast(text, "info");
            return;
        }
        if (error.isEmpty())
            error = reasonText();
        finish(false);
        refresh();
        if (!error.isEmpty())
            toast(error, "bad");
    }
    void finish(bool byUser) {
        const bool forGood = byUser && hosting(); // the guests need not wait for me to come back
        const bool guest = everIn && !(core && core->isHost());
        want = Want::Nothing;
        oldInvite.stop();
        if (core && core->sessionActive())
            forGood ? core->endSession() : core->disconnectSession();
        leftAt.start();
        saveTimer.stop();
        if (byUser)
            dropLastRoom();
        chat.endRoom(byUser);
        stopCountdown();
        people.clear();
        order.clear();
        lastRoster.clear();
        speaking.clear();
        rosterKnown = everIn = knocking = codeAlone = false;
        joinedWith.clear();
        worthKeeping.clear();
        waitingName.clear();
        offeredLink.clear();
        sharedLink.clear();
        seekSayTimer.stop();
        adjusting = false;
        scrubbing = false;
        if (std::exchange(ready, false))
            emit q->readyChanged();
        peers.setPeers({});
        updateKnocks();
        stale = true;
        if (guest)
            player().setSpeed(settings().speed()); // theirs was for the room only
    }

    QString reasonText() const {
        const QString reason = qs(core->lastErrorReason());
        // Anything but a code was only looked for on this network.
        if (codeAlone && (reason == u"no_host" || reason == u"unknown_code") && !wholeCode(ss(joinedWith)))
            return NormalizeRoomCode(ss(joinedWith)).size() == 6 && LooksLikeRoomCode(NormalizeRoomCode(ss(joinedWith)))
                           ? tr("No room on this network has this code. If it is from an older SyncPlay, type the host's address in front of it, like 192.168.1.5:49152 %1.").arg(joinedWith)
                           : tr("No room on this network has this password. Passwords do not work over the internet, so ask for the room's code or an invite.");
        static const QHash<QString, const char*> known{
                {"unknown_code", QT_TR_NOOP("No room has this code right now. Check it with your friend, or ask for a new one.")},
                {"no_host", QT_TR_NOOP("No room has this code right now. Check it with your friend, and make sure their room is open.")},
                {"new_room", QT_TR_NOOP("The host has opened a new room. Ask for the new code.")},
                {"too_many_attempts", QT_TR_NOOP("Too many wrong codes. Wait 5 minutes, then try again.")},
                {"removed", QT_TR_NOOP("The host has removed you from the room.")},
                {"declined", QT_TR_NOOP("The host did not let you in. Ask them for the code.")},
                {"newer_version", QT_TR_NOOP("This room needs a newer SyncPlay. Update SyncPlay, then join again.")},
                {"closed", QT_TR_NOOP("The host has closed the room.")},
                {"room_full", QT_TR_NOOP("This room is full. Ask the host to make room, then try again.")},
                {"not_secure", QT_TR_NOOP("The other side could not prove that it is your friend's room, so nothing was sent. Ask for a new code.")},
                {"no_board", QT_TR_NOOP("The internet cannot be reached from here. Check your connection, then try again.")},
                {"blocked", QT_TR_NOOP("Your two networks do not let you connect directly. Ask the host to send an invite link instead of the code, or use the same Wi-Fi.")},
                {"unreachable", QT_TR_NOOP("The room could not be reached. Make sure it is still open, or ask for a new invite.")},
                {"bad_url", QT_TR_NOOP("This invite has an address that does not work. Ask for a new one.")},
                {"no_port", QT_TR_NOOP("Your room could not be opened, because other programs use the network ports it needs. Restart SyncPlay and try again.")},
        };
        if (const auto i = known.constFind(reason); i != known.cend())
            return tr(*i);
        const QString said = qs(core->hintText()).trimmed();
        if (said.endsWith(u'.') && said.size() > 12)
            return said;
        return want == Want::Host ? tr("Your room could not be opened. Restart SyncPlay and try again.")
                                  : tr("The room could not be reached. Make sure it is still open, or ask for a new invite.");
    }

    void host(const QString& resumeCode = {}, int resumePort = 0) {
        begin(Want::Host);
        password = settings().roomPassword().trimmed();
        if (resumeCode.isEmpty() && settings().keepCode())
            core->setResumeCode(ss(settings().roomCode())); // empty the first time: then a new one is made
        if (!resumeCode.isEmpty()) {
            core->setResumeCode(ss(resumeCode));
            if (resumePort > 0)
                core->setSignalingPort(resumePort);
        }
        core->startHostSession();
        started();
        if (active()) {
            saveTimer.start();
            rememberRoom(false);
        }
    }
    void join(const QString& text) {
        const QString given = ChatText::unwrapped(text).left(4096);
        for (const auto& room : rooms)
            if (qs(room.address) == given && !given.isEmpty()) {
                knock(room);
                return;
            }
        const QVariantMap look = q->inspect(given);
        const auto target = SyncSession::parseJoinText(ss(given));
        if (!look["valid"].toBool() || !target.error.empty()) {
            error = look["hint"].toString();
            if (error.isEmpty())
                error = target.error.empty() ? tr("Enter the code or link your friend sent you.") : qs(target.error);
            refresh();
            return;
        }
        begin(Want::Guest);
        joinedWith = qs(target.code);
        codeAlone = target.addresses.empty();
        // A password is never written down, and a short "code" that lets me in was one.
        if ((look["kind"].toString() == u"link" || (look["kind"].toString() == u"code" && target.internet)) && given.size() <= 512)
            worthKeeping = given;
        core->joinTarget(target);
        started();
    }
    void knock(const SyncSession::NearbyRoom& room) {
        const SyncSession::NearbyRoom copy = room; // begin() may refresh the list
        begin(Want::Guest);
        knocking = true;
        core->knock(copy);
        started();
    }

    // ------------------------------------------------------------ invites

    // For friends of the host: the code is enough for SyncPlay 2. A 1.x host is found by its
    // address only, so there the one I came by goes along.
    QString guestInvite() const {
        const std::string code = core->sessionCode();
        if (!everIn || code.empty())
            return {};
        const auto host = std::find_if(lastRoster.begin(), lastRoster.end(), [](const auto& e) { return e.host; });
        const auto encoded = [](const std::string& s) { return QString::fromLatin1(QUrl::toPercentEncoding(qs(s))); };
        QString link = QStringLiteral("syncplay://join?code=") + encoded(code);
        if (host == lastRoster.end() || !host->v2)
            return core->serverUrl().empty() ? link : link + QStringLiteral("&url=") + encoded(core->serverUrl());
        link += QStringLiteral("&v=2");
        return wholeCode(code) ? link + QStringLiteral("&net=1") : link;
    }
    OldInvite::Room roomFor1x() const {
        OldInvite::Room room;
        if (!hosting())
            return room;
        room.code = core->sessionCode();
        room.home = core->serverUrl();
        if (room.home.starts_with("ws://127.") && !Settings::testMode())
            room.home.clear(); // no network at all
        room.port = core->hostPort();
        room.internet = settings().internetRooms();
        // The advertised address first: it is on the adapter that most likely faces the router.
        if (const auto start = room.home.find("://"); start != std::string::npos)
            room.addresses.push_back(room.home.substr(start + 3, room.home.rfind(':') - start - 3));
        for (const auto& a : core->interfaceAddresses())
            if (!a.empty() && std::find(room.addresses.begin(), room.addresses.end(), a) == room.addresses.end())
                room.addresses.push_back(a);
        return room;
    }
    void copyInvite1x() {
        if (hosting())
            oldInvite.start();
        else if (active())
            toast(tr("Only the host can make this link. Ask %1 to copy it for your friend.").arg(hostNameOr(tr("the host"))), "info");
        else
            toast(tr("Open a room first, then copy its link."), "info");
    }

    void openHistory() {
        if (hosting()) {
            chat.openHistory(QStringLiteral("mine"), false); // my room, whoever comes
            return;
        }
        // By name, not by the host's pid: the core makes a new pid at every start, so the chat
        // would be lost whenever the friend restarts the app.
        const QString host = hostNameOr(QString());
        if (!namelessHost(host))
            chat.openHistory(QStringLiteral("host:") + host.toCaseFolded(), false);
        else if (!joinedWith.isEmpty())
            chat.openHistory(QStringLiteral("code:") + joinedWith.toCaseFolded(), true);
    }

    // ------------------------------------------------------------ after a restart

    static QString roomFile() { return Settings::dataDir() + QStringLiteral("/room.dat"); }
    void rememberRoom(bool now) {
        if (!hosting())
            return;
        QJsonArray names;
        for (const auto& key : std::as_const(order))
            if (key != u"self") names.append(people[key].name);
        const QJsonObject o{{"code", qs(core->sessionCode())}, {"port", core->hostPort()}, {"name", view.room},
                            {"title", media.title}, {"path", media.path}, {"time", player().currentTime()},
                            {"people", names}, {"at", QDateTime::currentMSecsSinceEpoch()}};
        const auto write = [data = QJsonDocument(o).toJson(QJsonDocument::Compact), file = roomFile()] {
            const QByteArray sealed = protect(data, true);
            QSaveFile f(file);
            if (!sealed.isEmpty() && f.open(QIODevice::WriteOnly)) {
                f.write(sealed);
                f.commit();
            }
        };
        disk.start(write);
        if (now)
            disk.waitForDone(500);
    }
    QJsonObject lastRoom;
    void readLastRoom() {
        QFile f(roomFile());
        if (!f.open(QIODevice::ReadOnly))
            return;
        lastRoom = QJsonDocument::fromJson(protect(f.read(64 * 1024), false)).object();
        f.close();
        const qint64 age = QDateTime::currentMSecsSinceEpoch() - lastRoom["at"].toInteger();
        if (lastRoom["code"].toString().size() < 6 || age < 0 || age >= kRoomReturns) {
            lastRoom = {};
            QFile::remove(roomFile());
            return;
        }
        showLastRoom();
        auto* minute = new QTimer(q);
        QObject::connect(minute, &QTimer::timeout, q, [this, minute] {
            showLastRoom();
            if (lastRoom.isEmpty()) minute->deleteLater();
        });
        minute->start(30000);
    }
    void showLastRoom() {
        QVariantMap shown;
        const qint64 left = lastRoom["at"].toInteger() + kRoomReturns - QDateTime::currentMSecsSinceEpoch();
        if (!lastRoom.isEmpty() && left > 0) {
            QStringList names;
            for (const auto& n : lastRoom["people"].toArray()) names.append(n.toString());
            shown = {{"name", lastRoom["name"].toString()}, {"title", lastRoom["title"].toString()},
                     {"people", names}, {"minutesLeft", int((left + 59999) / 60000)}};
        } else if (!lastRoom.isEmpty()) {
            dropLastRoom();
            return;
        }
        if (shown != q->m_lastRoom) {
            q->m_lastRoom = shown;
            emit q->lastRoomChanged();
        }
    }
    void dropLastRoom() {
        lastRoom = {};
        disk.start([file = roomFile()] { QFile::remove(file); });
        if (!q->m_lastRoom.isEmpty()) {
            q->m_lastRoom.clear();
            emit q->lastRoomChanged();
        }
    }
    void answerLastRoom(bool reopen) {
        const QJsonObject room = lastRoom;
        if (!reopen || room.isEmpty()) {
            dropLastRoom();
            return;
        }
        host(room["code"].toString(), room["port"].toInt());
        const QString path = room["path"].toString();
        if (active() && !path.isEmpty() && !player().hasMedia()) {
            // Everything as it was, but paused: nobody's film starts by surprise.
            player().open(path, room["time"].toDouble());
            player().pause();
        }
    }

    // ------------------------------------------------------------ people

    QString nameOf(const QString& pid) const {
        const auto i = people.constFind(pid);
        return i == people.cend() ? tr("Someone") : i->name;
    }
    QString hostNameOr(const QString& fallback) const {
        for (const auto& p : people)
            if (p.host && !p.name.isEmpty()) return p.name;
        return fallback;
    }
    QString idOf(int id) const {
        for (auto i = people.cbegin(); i != people.cend(); ++i)
            if (i->id == id) return i.key();
        return {};
    }

    void peopleChanged() {
        updatePeople();
        stale = true;
        emit q->rosterChanged();
    }

    QString noteFor(const SyncSession::RosterEntry& e, bool playing) const {
        if (e.away) return tr("Connection lost, may come back");
        if (e.buffering) return tr("Loading");
        if (e.file == "opening") return tr("Opening the film");
        if (e.file == "different") return tr("Different file");
        if (!e.self && e.file != "missing" && e.time >= 0 && media.size > 0 && everIn) {
            const double behind = player().currentTime() - e.time;
            if (std::abs(behind) >= 5.0 && std::abs(behind) < 36000)
                return behind > 0 ? tr("%1 behind").arg(span(behind)) : tr("%1 ahead").arg(span(-behind));
        }
        if (e.host) return tr("Host");
        if (e.file == "missing") return tr("No film open yet");
        if (!e.v2) return tr("Older SyncPlay");
        if (playing) return tr("Watching");
        return e.ready ? tr("Ready") : tr("Not ready yet");
    }
    static QString span(double seconds) {
        const int s = int(std::lround(seconds));
        return s < 90 ? tr("%1 s").arg(s) : tr("%1 min").arg((s + 30) / 60);
    }

    void updatePeople() {
        if (!active())
            return;
        // While we are cut off nobody has left: they are only out of reach.
        const bool cutOff = everIn && (core->signalingState() != "Connected" || (!core->isHost() && !core->hostOnline()));
        if (!cutOff)
            lastRoster = core->roster();
        auto roster = lastRoster;
        if (cutOff)
            for (auto& e : roster)
                e.away = !e.self;
        const auto selfAt = std::find_if(roster.begin(), roster.end(), [](const auto& e) { return e.self; });
        if (selfAt == roster.end()) {
            SyncSession::RosterEntry me;
            me.pid = core->selfPid();
            me.name = ss(settings().nickname());
            me.self = me.v2 = true;
            me.host = core->isHost();
            roster.insert(roster.begin(), me);
        } else {
            std::rotate(roster.begin(), selfAt, selfAt + 1);
        }
        const bool playing = player().isPlaying() && player().hasMedia();
        QHash<QString, Person> now;
        QStringList keys;
        QHash<QString, Peer> shown;
        QHash<QString, int> twins; // rooms of 1.x hosts give names only
        bool recolored = false;
        for (const auto& e : roster) {
            Peer p;
            p.name = displayName(e.name, e.self ? tr("You") : e.host ? tr("Host") : tr("Guest"));
            QString key = e.self ? QStringLiteral("self") : qs(e.pid);
            if (key.isEmpty())
                key = QStringLiteral("name:%1#%2").arg(p.name).arg(++twins[p.name]);
            if (now.contains(key))
                continue;
            const auto old = people.constFind(key);
            p.id = old != people.cend() ? old->id : nextId++;
            recolored |= PeerModel::giveColor(p.name);
            p.color = PeerModel::colorFor(p.name);
            p.isSelf = e.self;
            p.isHost = e.host;
            p.ready = e.self ? ready : e.ready;
            p.buffering = e.self ? player().buffering() : e.buffering;
            p.speaking = speaking.contains(e.self ? qs(core->selfPid()) : qs(e.pid));
            p.inCall = e.inCall;
            p.micMuted = e.muted;
            p.away = e.away;
            p.pingMs = e.pingMs;
            SyncSession::RosterEntry said = e;
            if (e.self) {
                said.ready = ready;
                said.buffering = p.buffering;
                said.file = ss(presenceFile());
                said.away = false;
            }
            p.note = noteFor(said, playing);
            // 1.x cannot say that it is ready, and the host is the one who presses start.
            now.insert(key, {p.id, p.name, e.host, e.v2 && !e.host && !e.away && !p.ready});
            shown.insert(key, p);
            keys.append(key);
        }
        // Me, the host, then everybody in the order they came. Nobody changes places.
        QStringList sorted;
        for (const auto& k : std::as_const(keys)) if (shown[k].isSelf) sorted.append(k);
        for (const auto& k : std::as_const(keys)) if (shown[k].isHost && !shown[k].isSelf) sorted.append(k);
        for (const auto& k : std::as_const(order)) if (shown.contains(k) && !sorted.contains(k)) sorted.append(k);
        for (const auto& k : std::as_const(keys)) if (!sorted.contains(k)) sorted.append(k);

        const bool others = keys.size() > 1;
        if (rosterKnown && want != Want::Nothing) {
            for (const auto& k : std::as_const(sorted))
                if (k != u"self" && !people.contains(k)) chat.personJoined(now[k].name);
            for (const auto& k : std::as_const(order))
                if (k != u"self" && !now.contains(k)) {
                    chat.personLeft(k, people[k].name);
                    reactionRate.remove(k);
                }
        }
        const bool changed = order != sorted;
        people = now;
        order = sorted;
        if (hosting() || others)
            rosterKnown = true;
        QList<Peer> list;
        for (const auto& k : std::as_const(sorted))
            list.append(shown[k]);
        peers.setPeers(list);
        if (recolored)
            chat.colorsChanged();
        if (changed && hosting())
            rememberRoom(false);
        refreshPeople();
    }
    void refreshPeople() {
        int here = 0;
        bool everyone = true;
        for (const Peer& p : peers.peers())
            here += !p.away;
        for (const auto& p : std::as_const(people))
            everyone = everyone && !p.holdsUp;
        here = qMax(1, here);
        everyone = everyone && here > 1;
        if (here != view.people || everyone != view.everyone) {
            view.people = here;
            view.everyone = everyone;
            emit q->peopleChanged();
        }
    }
    void updateKnocks() {
        QVariantList list;
        if (hosting())
            for (const auto& k : core->pendingKnocks())
                if (list.size() < 20)
                    list.append(QVariantMap{{"pid", qs(k.pid)}, {"name", displayName(k.name, tr("Someone"))}});
        if (list != q->m_knocks) {
            q->m_knocks = list;
            emit q->knocksChanged();
        }
    }
    void updateNearby() {
        rooms = core && looking ? core->nearbyRooms() : std::vector<SyncSession::NearbyRoom>();
        QVariantList list;
        for (size_t i = 0; i < rooms.size(); ++i) {
            const auto& r = rooms[i];
            // An app that restarts opens a new room at the same address, and the old one is still
            // listed for some seconds. The address is what gets joined, so it is shown once.
            const bool replaced = std::any_of(rooms.begin() + std::ptrdiff_t(i) + 1, rooms.end(),
                                              [&](const auto& later) { return later.address == r.address; });
            if (!replaced && list.size() < 30)
                list.append(QVariantMap{{"name", displayName(r.name, tr("A room"))},
                                        {"title", ChatText::cleanLine(qs(r.title), 120)},
                                        {"people", std::clamp(r.people, 1, 99)}, {"address", qs(r.address)}});
        }
        if (list != nearby) {
            nearby = list;
            emit q->nearbyRoomsChanged();
        }
    }

    // ------------------------------------------------------------ the film

    void wirePlayer() {
        auto* p = MpvPlayer::instance();
        QObject::connect(p, &MpvPlayer::fileLoaded, q, [this] { fileLoaded(); });
        QObject::connect(p, &MpvPlayer::seekLanded, q, [this] {
            updateSuppressed();
            // Only now does the player report the new place; telling others at the moment of the
            // request sent them the old one.
            if (hosting() && !scrubbing && !reloading && !player().isSeeking())
                core->notifyLocalAction();
        });
        QObject::connect(p, &MpvPlayer::reloadStarted, q, [this] { reloading = true; updateSuppressed(); updateBuffering(); });
        QObject::connect(p, &MpvPlayer::reloadFinished, q, [this] {
            reloading = false;
            updateSuppressed();
            updateBuffering();
            if (hosting())
                core->notifyLocalAction();
            else if (active())
                core->resyncToLastKnownState();
        });
        QObject::connect(p, &MpvPlayer::bufferingChanged, q, [this] { updateBuffering(); });
        QObject::connect(p, &MpvPlayer::loadingChanged, q, [this] {
            if (player().loading()) failed = false;
            updateSuppressed();
            tellPresence();
            if (active()) refresh();
        });
        QObject::connect(p, &MpvPlayer::failed, q, [this] {
            failed = true;
            reloading = false;
            wantHostCopy = false;
            updateSuppressed();
            tellPresence();
        });
        QObject::connect(p, &MpvPlayer::mediaChanged, q, [this] {
            if (!player().hasMedia() && !player().loading())
                filmClosed();
            updateSuppressed();
        });
        QObject::connect(p, &MpvPlayer::durationChanged, q, [this] {
            chat.filmLengthChanged();
            const double d = player().duration();
            if (media.size > 0 && !media.hash.isEmpty() && d > 0 && std::abs(d - media.duration) > 0.5) {
                media.duration = d;
                announceMedia();
            }
        });
        // Whatever changed it (media keys, end of the film, minimising): the others follow. Not
        // while the core ticks: then it is the core itself, for a guest or to wait for someone,
        // and it tells everybody who it was. Reported from here it would be the host's doing.
        const auto follow = [this] {
            if (hosting() && !ticking && !reloading && !player().loading()) core->notifyLocalAction();
        };
        QObject::connect(p, &MpvPlayer::playingChanged, q, follow);
        QObject::connect(p, &MpvPlayer::speedChanged, q, follow);
    }
    void updateSuppressed() {
        // The player reports 0:00 while it opens or has nothing: that would throw everyone to the start.
        if (core)
            core->setStateBroadcastSuppressed(!player().hasMedia() || player().loading() || reloading || scrubbing || fresh);
    }
    void updateBuffering() {
        // While a stream comes back its position means nothing either, so no corrections then.
        if (core)
            core->setLocalBuffering(player().buffering() || reloading || player().recovering());
        if (active()) {
            updatePeople();
            refresh();
        }
    }

    void fileLoaded() {
        failed = false;
        reloading = false;
        const QString path = player().path();
        if (std::exchange(wantHostCopy, false)) {
            hostCopyPath = path;
            hostCopyFilm = hostFilm;
        }
        else if (path != hostCopyPath)
            hostCopyPath.clear();
        updateSuppressed();
        chat.filmLengthChanged();
        if (!active())
            return;
        identify();
        if (hosting()) {
            shareLink();
            core->notifyLocalAction();
        } else {
            core->resyncToLastKnownState(); // or we would sit at 0:00 beside a paused host
        }
        refresh();
    }
    void filmClosed() {
        media = {};
        ++hashJob;
        hashing = fresh = false;
        hostCopyPath.clear();
        sharedLink.clear();
        if (active()) {
            announceMedia();
            refresh();
        }
    }
    // A stream the host opened goes to the guests once it really plays, and only once: a stream
    // that drops and comes back must not ask everybody again.
    void shareLink() {
        const QString path = player().path();
        if (!player().isStream() || !playableLink(path)) {
            sharedLink.clear();
            return;
        }
        if (path == sharedLink)
            return;
        sharedLink = path;
        core->shareOpenUrl(ss(path));
    }
    // Finds out what is open here, so it can be compared. Reading the file happens elsewhere.
    void identify() {
        const int job = ++hashJob;
        hashing = fresh = false;
        if (!player().hasMedia()) {
            media = {};
            announceMedia(); // the film of an earlier room is no longer open
            return;
        }
        const QString path = player().path();
        media.path = path;
        media.title = ChatText::cleanLine(player().title(), 200, QFileInfo(path).completeBaseName());
        media.stream = player().isStream();
        media.duration = player().duration();
        media.size = 0;
        media.hash.clear();
        if (!hostCopyPath.isEmpty()) {
            tellPresence(); // it is the host's own file; nothing to compare
            return;
        }
        if (media.stream) {
            media.size = 1; // since 1.x: streams are compared by their address
            media.hash = QStringLiteral("url:") + path;
            announceMedia();
            return;
        }
        hashing = true;
        tellPresence();
        // First the news that there is another film, then where in it we are: or the others would
        // jump to 0:00 in the old one. A slow drive cannot hold this up for long.
        fresh = true;
        updateSuppressed();
        QTimer::singleShot(3000, q, [this, job] { if (job == hashJob) filmKnown(); });
        worker.start([this, job, path] {
            const qint64 size = QFileInfo(path).size();
            const std::string hash = PartialMediaHash(ss(path));
            QMetaObject::invokeMethod(q, [this, job, size, hash] {
                if (job != hashJob)
                    return; // another film by now
                hashing = false;
                media.size = size;
                media.hash = qs(hash);
                media.duration = player().duration();
                if (active()) {
                    announceMedia();
                    refresh();
                }
                filmKnown();
            }, Qt::QueuedConnection);
        });
    }
    void filmKnown() {
        if (!std::exchange(fresh, false))
            return;
        updateSuppressed();
        if (hosting())
            core->notifyLocalAction();
    }
    void announceMedia() {
        if (!core)
            return;
        core->setLocalMedia(ss(media.stream ? QString() : media.path), ss(media.title), media.size, media.duration, ss(media.hash));
        applyOptions(); // the title others see on their network
        tellPresence();
        if (hosting())
            rememberRoom(false);
    }
    QString fileStateNow() const {
        if (!active())
            return QStringLiteral("none");
        if (core->isHost())
            return media.size > 0 ? QStringLiteral("same") : QStringLiteral("none");
        const auto theirs = core->hostMedia();
        if (theirs.size <= 0 && !core->fileVerified())
            return QStringLiteral("none"); // the host has nothing open
        if (!hostCopyPath.isEmpty())
            return QStringLiteral("same");
        if (!player().hasMedia())
            return player().loading() ? QStringLiteral("checking") : QStringLiteral("missing");
        if (hashing || player().loading())
            return QStringLiteral("checking");
        return core->fileVerified() ? QStringLiteral("same") : QStringLiteral("different");
    }
    // What the others are told about my film.
    QString presenceFile() const {
        if (player().loading() || hashing) return QStringLiteral("opening");
        if (!hostCopyPath.isEmpty()) return QStringLiteral("stream");
        if (!player().hasMedia()) return QStringLiteral("missing");
        if (core && core->isHost()) return QStringLiteral("same");
        const QString s = fileStateNow();
        return s == u"none" || s == u"checking" ? QString() : s;
    }
    void tellPresence() {
        if (!active())
            return;
        const QString file = presenceFile(), all = file + (ready ? u'+' : u'-');
        if (std::exchange(toldPresence, all) == all)
            return;
        core->setPresence(ready, ss(file));
        updatePeople();
    }
    void hostMediaChanged() {
        stale = true;
        if (!active() || core->isHost())
            return;
        const auto m = core->hostMedia();
        const QString film = qs(m.title) + QString::number(m.size);
        if (!hostFilm.isEmpty() && film != hostFilm && m.size > 0) {
            setReady(false); // being ready was about the other film
            hostCopyPath.clear();
        }
        if (m.size > 0 && film != hostCopyFilm)
            hostCopyPath.clear(); // still open from another room
        if (m.size > 0) hostFilm = film;
        if (m.size != 1) offeredLink.clear(); // no longer a stream
        tellPresence();
    }
    void setReady(bool on) {
        if (ready == on || (on && !active()))
            return;
        ready = on;
        tellPresence();
        updatePeople();
        emit q->readyChanged();
    }

    // ------------------------------------------------------------ news from others

    void say(const QString& who, const QString& text) { emit q->remoteAction(who, text); }
    void someoneActed(const QString& who, const QString& action, double value) {
        // The same thing told twice (a repeat on the wire, an echo of my own request) is one event.
        const QString what = who + u'|' + action + u'|' + QString::number(value, 'f', 1);
        if (what == lastAction && lastActionAt.isValid() && lastActionAt.elapsed() < 1500)
            return;
        lastAction = what;
        lastActionAt.start();
        if (action == u"seek") { // a held arrow key: only where it ends
            pendingSeekWho = who;
            pendingSeekTo = std::isfinite(value) ? qBound(0.0, value, 1e6) : 0.0;
            seekSayTimer.start();
        } else if (action == u"play") {
            say(who, tr("%1 pressed play").arg(who));
        } else if (action == u"pause") {
            say(who, tr("%1 paused").arg(who));
        } else if (action == u"speed" && std::isfinite(value) && value > 0 && value < 100) {
            say(who, std::abs(value - 1.0) < 0.005 ? tr("%1 set normal speed").arg(who)
                                                   : tr("%1 set the speed to %2×").arg(who, QString::number(value, 'g', 3)));
        }
    }
    void reactionCame(const QString& pid, const QString& emoji) {
        if (!ChatText::isEmoji(emoji))
            return;
        auto& [since, n] = reactionRate[pid];
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - since > 1000) {
            since = now;
            n = 0;
        }
        if (++n > 5)
            return; // one person cannot cover the film
        emit q->reactionShown(emoji, pid.isEmpty() && !people.contains(pid) ? QString() : nameOf(pid));
    }
    void linkOffered(const QString& link) {
        if (!active() || core->isHost() || !playableLink(link))
            return;
        if (player().hasMedia() && player().path() == link && !failed)
            return; // already watching it
        offeredLink = link;
        stale = true;
        emit q->streamOffered(link, hostNameOr(tr("The host")));
    }
    void waitingCame(const QString& given, int seconds) {
        const QString name = given.isEmpty() ? QString() : ChatText::cleanLine(given, ChatText::kMaxName);
        if (!name.isEmpty() && seconds <= 0) {
            const QString text = tr("Going on without %1, who is still loading").arg(name);
            chat.addSystemLine(text);
            say(name, text);
            waitingName.clear();
        } else {
            waitingName = name;
        }
        stale = true;
    }

    // ------------------------------------------------------------ 3, 2, 1

    void countdownCame(double seconds) {
        if (!(seconds > 0)) {
            stopCountdown();
            return;
        }
        countEnd = QDateTime::currentDateTimeUtc().addMSecs(qint64(qMin(seconds, 10.0) * 1000));
        countStarted = true;
        countOn();
    }
    void countOn() {
        const qint64 left = QDateTime::currentDateTimeUtc().msecsTo(countEnd);
        setCount(left > 0 ? int((left + 999) / 1000) : 0);
        if (left > 0) {
            countTimer.start(int((left - 1) % 1000 + 1));
            return;
        }
        if (std::exchange(countStarted, false) && hosting()) {
            // The core starts everyone at the same moment; this only makes sure that we did.
            QTimer::singleShot(400, q, [this] {
                if (hosting() && !player().isPlaying() && count == 0 && player().hasMedia()) {
                    player().play();
                    core->notifyLocalAction();
                }
            });
        }
        refresh();
    }
    void stopCountdown() {
        countTimer.stop();
        countStarted = false;
        setCount(0);
    }
    void setCount(int n) {
        if (count == n)
            return;
        count = n;
        emit q->countdownChanged();
        stale = true;
    }

    // ------------------------------------------------------------ what the UI shows

    QString stateNow() {
        if (!active())
            return QStringLiteral("off");
        const bool connected = core->signalingState() == "Connected";
        bool someone = false;
        for (auto i = people.cbegin(); i != people.cend(); ++i)
            someone |= i.key() != u"self"; // a friend who dropped out for a moment still counts
        if (core->isHost()) {
            if (!connected)
                return everIn ? QStringLiteral("reconnecting") : QStringLiteral("starting");
            return someone || core->guestCount() > 0 ? QStringLiteral("together") : QStringLiteral("open");
        }
        if (connected && core->hostOnline())
            return QStringLiteral("together");
        return everIn ? QStringLiteral("reconnecting") : QStringLiteral("joining");
    }
    QString roomNameNow() const {
        if (!active())
            return {};
        if (core->isHost()) {
            const QString me = ChatText::cleanLine(settings().nickname(), ChatText::kMaxName);
            return me.isEmpty() ? tr("My room") : tr("%1's room").arg(me);
        }
        const QString host = hostNameOr(QString());
        return namelessHost(host) ? tr("Your friend's room") : tr("%1's room").arg(host);
    }
    QString syncNow() {
        if (view.state != u"together")
            return QStringLiteral("none");
        if (!waitingName.isEmpty() || player().buffering())
            return QStringLiteral("waiting");
        for (const Peer& p : peers.peers())
            if (p.buffering && !p.isSelf && !p.away)
                return QStringLiteral("waiting");
        if (!player().hasMedia() || media.path.isEmpty())
            return QStringLiteral("none");
        if (core->isHost())
            return QStringLiteral("synced");
        if (core->hostMedia().size <= 0 && !core->fileVerified())
            return QStringLiteral("none");
        // Two limits, so the word does not flicker around one.
        const double off = std::abs(core->syncDriftSeconds());
        adjusting = off > (adjusting ? 0.10 : 0.25);
        return adjusting ? QStringLiteral("adjusting") : QStringLiteral("synced");
    }
    QString statusNow() {
        const QString& s = view.state;
        if (s == u"off") return {};
        if (s == u"starting") return tr("Opening your room");
        if (s == u"open") return tr("Waiting for friends");
        if (s == u"joining") {
            if (knocking) return tr("Waiting to be let in");
            return core->signalingState() == "Connected" ? tr("Waiting for the host") : tr("Joining the room");
        }
        if (s == u"reconnecting")
            return core->isHost() ? tr("Reconnecting") : tr("Reconnecting to %1").arg(hostNameOr(tr("the host")));
        if (count > 0) return tr("Starting in %1").arg(count);
        if (!waitingName.isEmpty()) return tr("Waiting for %1 to load").arg(waitingName);
        if (player().buffering() && player().hasMedia()) return tr("Your film is loading");
        QStringList loading, away;
        for (const Peer& p : peers.peers()) {
            if (p.isSelf) continue;
            if (p.away) away.append(p.name);
            else if (p.buffering) loading.append(p.name);
        }
        if (loading.size() == 1) return tr("%1's film is loading").arg(loading[0]);
        if (loading.size() > 1) return tr("%1 people are loading").arg(loading.size());
        if (view.people < 2 && away.size() == 1) return tr("%1 lost the connection").arg(away[0]);
        if (view.people < 2) return tr("Waiting for friends");
        const QString file = fileStateNow();
        if (!core->isHost() && file == u"missing") return tr("%1 here, open your copy of the film").arg(view.people);
        if (!core->isHost() && file == u"different") return tr("%1 here, your file is a different one").arg(view.people);
        if (view.sync == u"adjusting") return tr("%1 watching, catching up").arg(view.people);
        if (view.sync == u"synced")
            return player().isPlaying() ? tr("%1 watching, in sync").arg(view.people) : tr("%1 here, paused").arg(view.people);
        return tr("%1 here").arg(view.people);
    }
    QVariantList reachNow() const {
        QVariantList out;
        if (!hosting())
            return out;
        for (const auto& r : core->reach()) {
            const QString kind = qs(r.kind), state = qs(r.state), why = qs(r.detail);
            QString text;
            if (kind == u"lan") {
                text = state == u"ready"    ? tr("People on your network can join")
                       : state == u"failed" ? tr("People on your network cannot join. Allow SyncPlay in the Windows firewall, then try again.")
                       : state == u"off"    ? tr("Your room is not shown on your network. You can change this in Settings.")
                                            : tr("Opening the room on your network");
            } else if (kind == u"internet") {
                text = state == u"ready"    ? (!core->passwordWorks() ? tr("Friends anywhere can join with the code")
                                                                  : tr("Friends anywhere can join with the code. Your password works on this network only."))
                       : state == u"off"    ? tr("Friends on other networks cannot use the code. You can change this in Settings.")
                       : state == u"failed" ? tr("The internet cannot be reached. Check your connection, then try again.")
                                            : tr("Getting ready for friends on other networks");
            } else if (kind == u"direct") {
                text = state == u"ready"    ? tr("Your router lets friends connect straight to you")
                       : state == u"off"    ? tr("The direct way in is switched off")
                       : state != u"failed" ? tr("Asking your router for a direct way in")
                       : why == u"cgnat"    ? tr("Your internet provider shares your address, so there is no direct way in. The code still works.")
                                            : tr("Your router did not open a direct way in. The code still works for most friends.");
            } else {
                continue;
            }
            out.append(QVariantMap{{"kind", kind}, {"state", state}, {"text", text}});
        }
        return out;
    }

    void refresh() {
        stale = false;
        const View old = view;
        const bool on = active();
        view.state = stateNow();
        if (view.state != old.state)
            updatePeople(); // who is out of reach, or back
        // No jumping to the next film by itself, and no repeat for guests. The same again is ignored.
        player().setRoomActive(view.state != u"off", hosting() ? false : view.state != u"off");
        if (view.state == u"together" || (view.state == u"open")) {
            if (!std::exchange(everIn, true)) {
                knocking = false;
                if (!worthKeeping.isEmpty())
                    settings().setLastJoin(std::exchange(worthKeeping, {}));
                openHistory();
                updateSuppressed();
                updateBuffering();
                toldPresence.clear();
                tellPresence();
                chat.backOnline();
            } else if (old.state == u"reconnecting") {
                toldPresence.clear();
                tellPresence();
                chat.backOnline();
            }
        }
        view.code = on ? qs(core->displayCode()) : QString();
        if (on && hosting() && settings().keepCode() && !view.code.isEmpty())
            settings().setRoomCode(view.code);
        view.room = roomNameNow();
        view.error = error;
        view.via.clear();
        view.encrypted = on && core->encrypted();
        if (on && !core->isHost() && view.state == u"together") {
            const QString via = qs(core->via());
            view.via = via == u"lan" ? tr("Same network") : via == u"direct" ? tr("Direct over the internet")
                       : via == u"internet" ? tr("Over the internet") : QString();
        }
        view.link = hosting() ? qs(core->inviteLink()) : QString();
        view.reach = reachNow();
        view.control = !on || core->isHost() || core->guestControlAllowed();
        view.fileState = fileStateNow();
        const auto theirs = on && !core->isHost() ? core->hostMedia() : SyncSession::HostMedia();
        view.hostTitle = ChatText::cleanLine(qs(theirs.title), 200);
        view.canWatch = (!theirs.streamId.empty() || !offeredLink.isEmpty()) && hostCopyPath.isEmpty() &&
                        view.fileState != u"same" && view.fileState != u"none";
        view.sync = syncNow();
        const double drift = on && !core->isHost() && view.sync != u"none" ? core->syncDriftSeconds() * 1000.0 : 0.0;
        if (std::abs(drift - view.drift) >= 10 || (drift == 0.0) != (view.drift == 0.0))
            view.drift = std::round(drift);
        view.status = statusNow();

        if (view.state != old.state || view.code != old.code || view.room != old.room || view.error != old.error)
            emit q->stateChanged();
        QString link1x = hosting() ? qs(core->inviteLink1x(true)) : QString();
        if (link1x.isEmpty() && hosting())
            link1x = qs(core->inviteLink1x(false));
        if (view.link != old.link || link1x != q->m_inviteLink1x) {
            q->m_inviteLink1x = link1x;
            emit q->inviteChanged();
        }
        if (view.status != old.status || view.via != old.via || view.encrypted != old.encrypted) emit q->statusChanged();
        if (view.reach != old.reach) emit q->reachChanged();
        if (view.sync != old.sync || view.drift != old.drift) emit q->syncChanged();
        if (view.control != old.control) emit q->controlChanged();
        if (view.fileState != old.fileState || view.hostTitle != old.hostTitle || view.canWatch != old.canWatch)
            emit q->fileStateChanged();
        if (view.fileState != old.fileState)
            tellPresence();
        if (on)
            refreshPeople();
        else if (view.people != 1 || view.everyone) {
            view.people = 1;
            view.everyone = false;
            emit q->peopleChanged();
        }
    }

    // ------------------------------------------------------------ ChatLink

    bool online() const override { return active() && core->signalingState() == "Connected" && everIn; }
    bool someoneHere() const override { return active() && core->transportConnected(); }
    bool send(const Message& m) override {
        SyncSession::ChatMessage out;
        out.id = ss(m.id);
        out.text = ss(m.text);
        out.film = m.film;
        out.replyId = ss(m.replyId);
        out.replySender = ss(m.replySender);
        out.replyText = ss(m.replyText);
        out.imageShareId = ss(m.image);
        return core->sendChat(out);
    }
    QString sendFile(const QString& path) override {
        std::string id;
        const bool ok = core && core->sendSharedFile(ss(path), &id);
        if (ok) plan();
        return ok ? qs(id) : QString();
    }
    void acceptFile(const QString& share, const QString& folder) override {
        if (core) acceptInto(*core, ss(share), ss(folder));
    }
    void declineFile(const QString& share) override { if (core) core->declineShare(ss(share)); }
    QString fileOwner(const QString& share) const override {
        if (core)
            for (const auto& o : core->pendingShareOffers())
                if (qs(o.id) == share) return qs(o.pid);
        return {};
    }
    void react(const QString& id, const QString& emoji, bool on) override { if (core) core->sendChatReaction(ss(id), ss(emoji), on); }
    void typing(bool on) override { if (core) core->sendTyping(on); }
    void seen(const QString& id) override { if (core) core->sendSeen(ss(id)); }
    QString myName() const override { return settings().nickname(); }
    double filmTime() const override { return player().hasMedia() ? player().currentTime() : -1.0; }
    double filmLength() const override {
        const double mine = player().hasMedia() ? player().duration() : 0.0;
        return mine > 0 || !active() ? mine : core->hostMedia().duration;
    }
    void grabFrame(std::function<void(QImage)> done) override {
        if (!player().hasMedia() || !player().hasVideo())
            done(QImage());
        else
            player().grabFrame(QSize(1920, 1920), std::move(done));
    }
};

// ---------------------------------------------------------------- the public face

Session::Session(QObject* parent) : QObject(parent) {}
Session::~Session() = default;
Session* Session::instance() {
    static Session* s = nullptr;
    if (!s) {
        s = new Session;
        s->d.reset(new Private(s));
        s->d->readLastRoom();
    }
    return s;
}
Session* Session::create(QQmlEngine*, QJSEngine*) {
    auto* s = instance();
    QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership);
    return s;
}

QString Session::state() const { return d->view.state; }
bool Session::active() const { return d->view.state != u"off"; }
bool Session::isHost() const { return d->hosting(); }
QString Session::code() const { return d->view.code; }
QString Session::inviteLink() const { return d->view.link; }
QString Session::roomName() const { return d->view.room; }
QString Session::error() const { return d->view.error; }
QString Session::statusText() const { return d->view.status; }
QVariantList Session::reach() const { return d->view.reach; }
QString Session::via() const { return d->view.via; }
bool Session::encrypted() const { return d->view.encrypted; }
PeerModel* Session::peers() const { return &d->peers; }
int Session::peopleCount() const { return d->view.people; }
ChatModel* Session::chat() const { return &d->chat; }
QString Session::syncState() const { return d->view.sync; }
double Session::driftMs() const { return d->view.drift; }
bool Session::canControl() const { return d->view.control; }
QString Session::fileState() const { return d->view.fileState; }
QString Session::hostMediaTitle() const { return d->view.hostTitle; }
bool Session::canWatchHostFile() const { return d->view.canWatch; }
bool Session::ready() const { return d->ready; }
void Session::setReady(bool on) { d->setReady(on); }
bool Session::everyoneReady() const { return d->view.everyone; }
int Session::countdown() const { return d->count; }
QVariantList Session::nearbyRooms() const { return d->nearby; }
bool Session::lookingNearby() const { return d->looking; }

void Session::setLookingNearby(bool on) {
    if (d->looking == on)
        return;
    d->looking = on;
    if (on) {
        d->ensureCore().startLanDiscovery();
        d->tick();
    } else if (d->core) {
        d->core->stopLanDiscovery();
    }
    d->updateNearby();
    emit nearbyRoomsChanged();
}

QVariantList Session::networkInterfaces() const {
    d->ensureCore();
    return d->listInterfaces();
}

void Session::host() {
    if (!d->hosting())
        d->host();
}

void Session::newCode() {
    if (!d->hosting()) {
        d->toast(d->active() ? tr("Only the host can change the code.") : tr("Open a room first. It gets a new code by itself."), "info");
        return;
    }
    const std::string before = d->core->sessionCode();
    d->core->newCode();
    d->rememberRoom(false);
    d->refresh();
    d->plan();
    if (d->core->sessionCode() == before)
        d->toast(tr("The code could not be changed. Leave the room and open a new one."), "bad");
    else if (!d->core->passwordWorks())
        d->toast(tr("New code. The old one and its invites no longer work. Everyone here stays."), "good");
    else
        d->toast(tr("New code. The old one and its invites no longer work, but your room password still does. Everyone here stays."), "good");
}

void Session::join(const QString& text) { d->join(text); }

QVariantMap Session::inspect(const QString& text) const {
    const auto answer = [](bool valid, const char* kind, const QString& hint) {
        return QVariantMap{{"valid", valid}, {"kind", QString::fromLatin1(kind)}, {"hint", hint}};
    };
    const QString t = ChatText::unwrapped(text);
    if (t.isEmpty())
        return answer(false, "", tr("Enter the code or link your friend sent you."));
    if (t.size() > 4096)
        return answer(false, "", tr("That is too long to be a code or an invite."));
    for (const auto& room : d->rooms)
        if (qs(room.address) == t)
            return answer(true, "link", tr("Ask to join %1").arg(displayName(room.name, tr("this room"))));

    const auto spaced = [](const QString& code) { return code.size() == 8 ? code.first(4) + u'-' + code.last(4) : code; };
    const bool link = t.contains(QStringLiteral("://")) || t.startsWith(u"syncplay:", Qt::CaseInsensitive);
    if (link) {
        const QString scheme = t.section(u':', 0, 0).toLower();
        const bool web = scheme == u"http" || scheme == u"https";
        if (!web && scheme != u"syncplay" && scheme != u"ws" && scheme != u"wss")
            return answer(false, "", tr("This is not an invite to a room."));
        if (web && !t.contains(QStringLiteral("code="), Qt::CaseInsensitive))
            return answer(false, "", tr("This is a web address, not an invite to a room."));
        const auto target = SyncSession::parseJoinText(ss(t));
        if (!target.error.empty())
            return answer(false, "link", qs(target.error));
        if (target.code.empty())
            return answer(false, "link", tr("This invite has no code. Ask your friend to copy it again."));
        return answer(true, "link", tr("Invite to room %1").arg(spaced(qs(target.code))));
    }
    // A code, as far as it has been typed. Dashes, spaces and case never matter.
    static const QString alphabet = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZ23456789");
    QString code;
    bool onlyCode = true, confusing = false;
    for (const QChar c : t.toUpper()) {
        if (c == u'-' || c.isSpace() || c == u'\u2013' || c == u'\u2014' || c == u'\u2011')
            continue;
        code.append(c);
        confusing |= QStringView(u"01IO").contains(c);
        onlyCode &= alphabet.contains(c) || QStringView(u"01IO").contains(c);
    }
    const bool oneWord = !t.contains(u' ') || code.size() == 8;
    if (onlyCode && oneWord && code.size() <= 8) {
        // An unfinished code may just as well be a password, which is good for rooms on this
        // network. So it can be tried at any length, and the hint tells both.
        if (code.isEmpty())
            return answer(false, "", tr("Enter the code or link your friend sent you."));
        if (confusing && code.size() < 8)
            return answer(true, "password", tr("Codes have no 0, O, 1 or I. As a password it works on this network only."));
        if (code.size() == 6)
            return answer(true, "code", tr("Two more characters. A 6-character code is from an older SyncPlay: type the host's address in front of it, like 192.168.1.5:49152 %1.").arg(code));
        if (code.size() == 7)
            return answer(true, "code", tr("One more character. As a password it works on this network only."));
        if (code.size() < 8)
            return answer(true, "code", tr("%1 more characters. As a password it works on this network only.").arg(8 - code.size()));
        if (!confusing)
            return answer(true, "code", tr("Room %1").arg(spaced(code)));
    }
    // "ws://host:port CODE" is handled above; "192.168.1.5:49152 ABC123" is the same without ws.
    const auto target = SyncSession::parseJoinText(ss(t));
    if (target.error.empty() && !target.addresses.empty() && !target.code.empty())
        return answer(true, "link", tr("Room %1 at that address").arg(spaced(qs(target.code))));
    const bool path = t.contains(u'\\') || t.contains(u'/') || (t.size() > 2 && t[1] == u':');
    if (path)
        return answer(false, "", tr("This is a file, not a room code."));
    if (t.size() > 128 || !target.error.empty())
        return answer(false, "", target.error.empty() ? tr("That is too long to be a code or a password.") : qs(target.error));
    return answer(true, "password", tr("A room password. It works on this network only."));
}

void Session::joinNearby(const QString& address, const QString& code) {
    for (const auto& room : d->rooms) {
        if (qs(room.address) != address)
            continue;
        if (code.trimmed().isEmpty()) {
            d->knock(room);
            return;
        }
        auto target = SyncSession::parseJoinText(ss(ChatText::unwrapped(code)));
        if (!target.error.empty() || target.code.empty()) {
            d->error = target.error.empty() ? tr("Enter the code your friend sent you.") : qs(target.error);
            d->refresh();
            return;
        }
        target.addresses.insert(target.addresses.begin(), room.address);
        target.requireV2 = room.v2;
        target.internet = false; // this very room, so a wrong code is known at once
        d->begin(Private::Want::Guest);
        d->joinedWith = qs(target.code);
        d->core->joinTarget(target);
        d->started();
        return;
    }
    d->error = tr("That room is no longer open. Look for it again, or ask for the code.");
    d->refresh();
}

void Session::leave() {
    if (d->want == Private::Want::Nothing) {
        if (!d->error.isEmpty()) {
            d->error.clear();
            d->refresh();
        }
        return;
    }
    d->finish(true);
    d->error.clear();
    d->refresh();
    d->plan();
}

void Session::copyInvite() {
    if (!d->hosting()) {
        const QString link = d->active() ? d->guestInvite() : QString();
        if (link.isEmpty()) {
            d->toast(d->active() ? tr("You can copy the invite once you are in the room.") : tr("Open a room first, then copy its invite."), "info");
            return;
        }
        App::instance()->copyText(link);
        // I came with a password and know no other code.
        const bool hereOnly = !link.contains(u"&url=") && !link.contains(u"&net=1");
        d->toast(hereOnly ? tr("Invite copied. It works on this network only.") : tr("Invite copied. Paste it to your friends."), "good");
        return;
    }
    const QString link = d->view.link.isEmpty() ? d->view.code : d->view.link;
    App::instance()->copyText(link);
    d->toast(d->view.link.isEmpty() ? tr("Code copied. Paste it to your friends.") : tr("Invite copied. Paste it to your friends."), "good");
}

void Session::startTogether() {
    if (!d->hosting())
        return;
    if (!MpvPlayer::instance()->hasMedia()) {
        d->toast(tr("Open a film first. Then everyone can start together."), "info");
        return;
    }
    if (d->count > 0 || MpvPlayer::instance()->isPlaying())
        return;
    if (d->view.people < 2) {
        MpvPlayer::instance()->play();
        d->core->notifyLocalAction();
        return;
    }
    d->core->startCountdown(3);
    if (d->count == 0) // the core tells the others; my own screen counts from now
        d->countdownCame(3.0);
    d->plan();
}

bool Session::cancelCountdown() {
    if (d->count == 0 || !d->hosting())
        return false;
    d->core->startCountdown(0);
    d->stopCountdown();
    d->refresh();
    return true;
}

void Session::watchHostFile() {
    if (!d->active() || d->core->isHost())
        return;
    const auto film = d->core->hostMedia();
    if (film.streamId.empty() && !d->offeredLink.isEmpty()) { // a stream they said no to before: ask again
        emit streamOffered(d->offeredLink, hostName());
        return;
    }
    if (film.streamId.empty()) {
        d->toast(tr("%1 does not share this film. Ask them to allow it in Settings, or open your own copy.").arg(hostName()), "info");
        return;
    }
    d->wantHostCopy = true;
    d->hostCopyPath.clear();
    auto* p = MpvPlayer::instance();
    // Where the host is now, so the first pictures are the right ones.
    const double drift = d->core->syncDriftSeconds();
    const double at = drift == 0.0 ? -1.0 : std::max(0.0, p->currentTime() - drift);
    p->openRemoteFile(qs(film.streamId), ChatText::cleanLine(qs(film.title), 200, tr("The host's film")), film.size, at);
    d->tellPresence();
}

void Session::react(const QString& emoji) {
    if (!d->active() || !ChatText::isEmoji(emoji) || emoji.toUtf8().size() > 16)
        return;
    if (d->lastReaction.isValid() && d->lastReaction.elapsed() < 250)
        return;
    d->lastReaction.start();
    d->core->sendReaction(ss(emoji));
    emit reactionShown(emoji, tr("You"));
}

void Session::removePeer(int id) {
    if (!d->hosting())
        return;
    const QString key = d->idOf(id);
    if (!key.isEmpty() && key != u"self" && !key.startsWith(u"name:"))
        d->core->removePeer(ss(key));
}

void Session::acceptStream(const QString& url) {
    // Only what was really offered in this room.
    if (!d->active() || url.isEmpty() || url != d->offeredLink)
        return;
    d->hostCopyPath.clear();
    d->wantHostCopy = false;
    MpvPlayer::instance()->open(url);
}

void Session::resync() {
    auto* p = MpvPlayer::instance();
    if (!d->active())
        d->toast(tr("You are not in a room, so there is nobody to be in step with."), "info");
    else if (d->core->isHost())
        d->toast(tr("This is your room: the others follow your film."), "info");
    else if (d->view.state != u"together")
        d->toast(tr("You are not connected right now. Your film catches up by itself as soon as you are."), "info");
    else if (!p->hasMedia())
        d->toast(tr("Open the film first, then you can be in step with %1.").arg(hostName()), "info");
    else {
        const double off = std::abs(d->core->syncDriftSeconds());
        const bool playing = p->isPlaying();
        if (!d->core->resyncToLastKnownState())
            d->toast(tr("%1 has not started a film yet.").arg(hostName()), "info");
        else if (off < 2.0 && playing == p->isPlaying()) // a jump this small is not seen
            d->toast(tr("You are in step with %1.").arg(hostName()), "good");
        d->plan();
    }
}

void Session::retryInternet() {
    if (!d->active()) {
        d->toast(tr("Open or join a room first."), "info");
        return;
    }
    if (!d->core->isHost()) {
        const bool cutOff = d->view.state != u"together";
        d->core->networkChanged(); // tries at once instead of waiting for its turn
        d->plan();
        d->toast(cutOff ? tr("Trying to reach %1 again.").arg(d->hostNameOr(tr("the host")))
                        : tr("You are connected to %1.").arg(d->hostNameOr(tr("the host"))), cutOff ? "info" : "good");
        return;
    }
    const auto any = [this](const char* state) {
        for (const auto& road : d->core->reach())
            if (road.state == state) return true;
        return false;
    };
    const bool failed = any("failed");
    d->core->retryRoads();
    d->refresh();
    d->plan();
    if (any("working"))
        return; // the room screen shows it
    if (any("failed"))
        d->toast(tr("That did not help yet. Check your connection, then try again."), "warn");
    else if (failed)
        d->toast(tr("It works now. Friends can join."), "good");
    else if (!Settings::instance()->internetRooms())
        d->toast(tr("Friends on your network can join. For others, switch on internet rooms in Settings."), "info");
    else
        d->toast(tr("Everything is fine. Friends can join."), "good");
}

void Session::shutdown(int waitMs) {
    QElapsedTimer clock;
    clock.start();
    const auto left = [&] { return int(std::max<qint64>(1, waitMs - clock.elapsed())); };
    if (d->hosting())
        d->rememberRoom(true); // the room may come back after a restart
    d->want = Private::Want::Nothing;
    d->chat.shutdown(left());
    d->tickTimer.stop();
    d->slowTimer.stop();
    d->saveTimer.stop();
    if (d->core) {
        if (d->core->sessionActive())
            d->core->disconnectSession();
        // A few more turns, so the goodbyes leave the PC.
        for (int i = 0; i < 5 && clock.elapsed() < waitMs; ++i) {
            d->core->tick();
            QThread::msleep(5);
        }
        d->core->setWake({});
        m_core = nullptr;
        d->core.reset();
    }
    d->disk.waitForDone(left());
    d->worker.waitForDone(left());
    d->people.clear();
    d->order.clear();
    d->peers.setPeers({});
    d->refresh();
}

void Session::setSpeaking(const QStringList& pids) {
    if (d->speaking == pids)
        return;
    d->speaking = pids;
    d->updatePeople();
}

QString Session::hostName() const { return d->hostNameOr(tr("The host")); }

void Session::setScrubbing(bool on) {
    if (d->scrubbing == on)
        return;
    d->scrubbing = on;
    d->updateSuppressed();
    if (!on && d->hosting() && !MpvPlayer::instance()->isSeeking())
        d->core->notifyLocalAction();
}

void Session::ownMediaChosen() {
    d->wantHostCopy = false;
    d->hostCopyPath.clear();
}
