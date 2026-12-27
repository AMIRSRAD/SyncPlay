#include "Voice.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <cmath>
#include <deque>
#include <mutex>
#include <set>

#include "Settings.h"
#include "src/voice/voice_engine.h"

namespace {
constexpr double kDuck = 0.35;           // the film under a friend's voice, about 9 dB down
constexpr int kDuckHoldMs = 1200;        // and up again only after a real pause
constexpr int kKeyTailMs = 200;          // people let go of the key before the last sound is out
constexpr int kAloneMs = 15000;          // a dropped connection may come back this long
constexpr int kNoAnswerMs = 10000;       // then we say that some friends cannot answer at all
constexpr size_t kMaxWaiting = 25;       // half a second of packets

// mpv calls a device "wasapi/{guid}"; Windows calls the same one "{0.0.0.00000000}.{guid}".
std::string outputDevice(const QString& mpvName) {
    if (!mpvName.startsWith(QLatin1String("wasapi/")))
        return {};
    const QString id = mpvName.mid(7);
    return (id.contains(QLatin1String("}.{")) ? id : QStringLiteral("{0.0.0.00000000}.") + id).toStdString();
}
}

struct Voice::Private {
    enum class Mode { Off, Meter, Call };
    enum class Peers { None, Group, Legacy }; // Legacy: one 1.x peer, uncompressed

    Private(Voice* owner, VoiceWorld w) : q(owner), world(std::move(w)), engineOwner(world.engine()), engine(*engineOwner) {}

    Voice* q;
    VoiceWorld world;
    std::unique_ptr<VoiceEngine> engineOwner;
    VoiceEngine& engine;
    QThreadPool pool; // one thread: opening a sound device can take a second

    bool active = false, testing = false, userMuted = false, held = false;
    bool legacyCalling = false;
    bool announced = false;      // the others were told that I am in the call
    bool toldMuted = false;
    QString why;
    Peers peers = Peers::None;
    bool someoneCalling = false;
    std::set<std::string> known, inCall; // pids of the 2.x peers here, and of those in the call

    std::atomic<Mode> wanted{Mode::Off};
    Mode running = Mode::Off;
    bool working = false;        // the pool is starting or stopping the engine

    QTimer tick, keyTail, alone, unanswered;
    bool answered = false;       // by the 1.x peer, or we have said that nobody does
    int ticks = 0;
    double level = 0.0;
    bool talking = false;
    QStringList speaking;
    qint64 friendUntil = 0;
    bool ducked = false;

    bool micsAsked = false;
    QVariantList mics;

    std::mutex outMutex;         // the engine's worker fills it, the GUI thread sends
    std::deque<std::vector<uint8_t>> out;

    bool muted() const { return Settings::instance()->pushToTalk() ? !held : userMuted; }

    VoiceEngine::Options options() const {
        const Settings* s = Settings::instance();
        VoiceEngine::Options o;
        o.microphone = s->microphone().toStdString();
        o.output = outputDevice(s->audioDevice()); // friends sound where the film does
        o.volume = s->voiceVolume() / 100.0;
        o.threshold = s->voiceThreshold();
        o.noiseSuppression = s->noiseSuppression();
        o.echoCancellation = s->echoCancellation();
        return o;
    }

    // Who is here, and can we talk to them?
    void look() {
        const bool inRoom = world.inRoom();
        std::set<std::string> nowKnown, nowInCall;
        int old = 0;
        bool oldCalls = false;
        if (inRoom) {
            for (const auto& p : world.roster()) {
                if (p.self || p.away)
                    continue;
                if (p.v2 && !p.pid.empty()) {
                    nowKnown.insert(p.pid);
                    if (p.inCall)
                        nowInCall.insert(p.pid);
                } else {
                    ++old;
                    oldCalls = p.inCall;
                }
            }
        }
        const Peers before = peers;
        peers = !nowKnown.empty() ? Peers::Group : old == 1 ? Peers::Legacy : Peers::None;
        if (peers != Peers::Legacy)
            legacyCalling = false;
        else if (before != Peers::Legacy)
            legacyCalling = oldCalls; // it may have called before we were listening
        if (peers != Peers::None)
            why.clear();
        else if (!inRoom)
            why = Voice::tr("Open or join a room first. Then you can talk to everyone in it.");
        else if (world.reconnecting())
            why = Voice::tr("The connection dropped. You can talk again as soon as it is back.");
        else if (old > 1)
            why = Voice::tr("Your friends use an older SyncPlay, which can only call one person. Ask them to update.");
        else
            why = Voice::tr("Nobody else is here yet. You can talk as soon as a friend joins.");
        someoneCalling = !active && (!nowInCall.empty() || legacyCalling);

        for (const auto& pid : inCall)
            if (!nowInCall.contains(pid))
                engine.removeSpeaker(pid);
        if (before == Peers::Legacy && peers != Peers::Legacy)
            engine.removeSpeaker({});
        // A newcomer does not know yet who is in the call.
        const bool newcomer = std::any_of(nowKnown.begin(), nowKnown.end(), [&](const auto& pid) { return !known.contains(pid); });
        known = std::move(nowKnown);
        inCall = std::move(nowInCall);

        if (active) {
            if (!inRoom) {
                end({});
            } else if (peers == Peers::None && old > 1) {
                end(Voice::tr("The call ended: with an older SyncPlay in the room, only two people can talk."));
            } else if (peers == Peers::None) {
                announced = false;
                if (!alone.isActive())
                    alone.start(kAloneMs);
            } else {
                alone.stop();
                if (peers != before) {
                    connectEngine();
                    announced = false;
                }
                if (newcomer)
                    announced = false;
                announce();
            }
        }
        emit q->changed();
    }

    // Tells the others that I am in the call, once the sound runs, and when I mute.
    void announce() {
        if (!active || running != Mode::Call)
            return;
        // With push-to-talk the key is not worth a message each time: `speaking` shows it.
        const bool mute = Settings::instance()->pushToTalk() ? false : userMuted;
        if (announced && mute == toldMuted)
            return;
        if (peers == Peers::Group)
            world.sendCall(true, mute);
        else if (peers == Peers::Legacy && !announced) {
            world.sendLegacyCall(true);
            // The Android app speaks as 1.x does but has no calls, and nothing tells the two apart.
            if (!answered && !legacyCalling)
                unanswered.start(kNoAnswerMs);
        } else if (peers == Peers::None)
            return;
        announced = true;
        toldMuted = mute;
    }

    void connectEngine() {
        const bool legacy = peers == Peers::Legacy;
        if (legacy) {
            engine.setPacketCallback(nullptr);
            engine.setPcmCallback([this](std::vector<uint8_t> pcm) { queueOut(std::move(pcm)); });
        } else {
            engine.setPcmCallback(nullptr);
            engine.setPacketCallback([this](std::vector<uint8_t> packet, uint16_t seq) {
                packet.insert(packet.begin(), {static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq & 0xff)});
                queueOut(std::move(packet));
            });
        }
        std::lock_guard lock(outMutex);
        out.clear(); // it may still hold the other kind
    }

    // Engine worker thread.
    void queueOut(std::vector<uint8_t> frame) {
        bool first;
        {
            std::lock_guard lock(outMutex);
            first = out.empty();
            if (out.size() >= kMaxWaiting) // the window is busy; old speech is worthless
                out.pop_front();
            out.push_back(std::move(frame));
        }
        if (first)
            QMetaObject::invokeMethod(q, [this] { sendOut(); }, Qt::QueuedConnection);
    }

    void sendOut() {
        std::deque<std::vector<uint8_t>> frames;
        {
            std::lock_guard lock(outMutex);
            frames.swap(out);
        }
        if (!active || !announced)
            return;
        for (const auto& frame : frames) {
            if (peers == Peers::Group)
                world.sendVoice(frame);
            else if (peers == Peers::Legacy)
                world.sendLegacyVoice(frame);
        }
    }

    // Brings the engine to where it should be. Clicks faster than the sound card just change the goal.
    void apply() {
        wanted = active ? Mode::Call : testing ? Mode::Meter : Mode::Off;
        engine.setMuted(!active || muted());
        if (wanted != Mode::Off && !tick.isActive())
            tick.start(50);
        if (working || wanted == running)
            return;
        working = true;
        pool.start([this, o = options()] {
            const Mode goal = wanted;
            bool ok = true;
            std::string error;
            if (goal == Mode::Off) {
                engine.stop();
            } else {
                engine.setListenOnly(goal == Mode::Meter);
                ok = engine.start(o);
                error = engine.error();
            }
            const auto found = goal == Mode::Off ? std::vector<VoiceEngine::Device>{} : VoiceEngine::microphones();
            QMetaObject::invokeMethod(q, [this, goal, ok, error, found] {
                if (goal != Mode::Off)
                    setMics(found);
                applied(goal, ok, QString::fromStdString(error));
            }, Qt::QueuedConnection);
        });
    }

    void applied(Mode goal, bool ok, const QString& error) {
        working = false;
        running = ok ? goal : Mode::Off;
        if (ok && goal != Mode::Off)
            engine.setOptions(options()); // they may have changed meanwhile
        setProblem(wanted == Mode::Off ? QString() : error);
        if (!ok) {
            if (goal == Mode::Call && active) {
                active = false;
                alone.stop();
                // Without a call the words need not stand above the chat for the rest of the evening.
                QTimer::singleShot(12000, q, [this] { if (!active && !testing) { setProblem({}); emit q->changed(); } });
            }
            if (goal == Mode::Meter)
                testing = false;
            look();
        }
        announce();
        apply();
        if (wanted == Mode::Off && running == Mode::Off)
            rest();
        emit q->changed();
    }

    void setProblem(const QString& text) {
        if (text == q->m_problem)
            return;
        q->m_problem = text;
        if (!text.isEmpty())
            world.toast(text, QStringLiteral("warn"));
        emit q->changed();
    }

    // Nothing to watch any more.
    void rest() {
        tick.stop();
        level = 0.0;
        talking = false;
        emit q->levelChanged();
        setSpeaking({});
        duck(false);
    }

    void end(const QString& reason) {
        if (!active)
            return;
        active = false;
        if (announced && world.inRoom()) {
            if (peers == Peers::Legacy)
                world.sendLegacyCall(false);
            else
                world.sendCall(false, false);
        }
        if (peers == Peers::Legacy)
            legacyCalling = false; // 1.x ends its side too and does not say so
        announced = false;
        alone.stop();
        unanswered.stop();
        keyTail.stop();
        held = false;
        apply();
        duck(false);
        setSpeaking({});
        if (!reason.isEmpty())
            world.toast(reason, QStringLiteral("info"));
        someoneCalling = !inCall.empty() || legacyCalling;
        emit q->changed();
    }

    // Twenty times a second, only during a call or a microphone test.
    void onTick() {
        const double newLevel = engine.micLevel();
        const bool newTalking = active && engine.talking();
        if (std::abs(newLevel - level) > 0.004 || newTalking != talking || (newLevel == 0.0 && level != 0.0)) {
            level = newLevel;
            talking = newTalking;
            emit q->levelChanged();
        }
        const qint64 now = QDeadlineTimer::current().deadline();
        if (active) {
            QStringList who;
            bool friends = false;
            for (const auto& s : engine.speakers()) {
                if (!s.talking)
                    continue;
                friends = true;
                who << QString::fromStdString(s.id); // empty for the one 1.x peer
            }
            if (talking)
                who << QString::fromStdString(world.selfPid());
            setSpeaking(who);
            if (friends)
                friendUntil = now + kDuckHoldMs;
            duck(now < friendUntil && Settings::instance()->duckFilmWhenTalking());
        }
        if (++ticks % 20 == 0 && running != Mode::Off && !working)
            setProblem(QString::fromStdString(engine.error())); // unplugged, or back again
        if (ticks % 60 == 0 && testing)
            refreshMics(); // the list is on screen
    }

    void setSpeaking(const QStringList& pids) {
        if (pids == speaking)
            return;
        speaking = pids;
        world.speaking(pids);
    }

    void duck(bool on) {
        if (!on)
            friendUntil = std::min<qint64>(friendUntil, QDeadlineTimer::current().deadline());
        if (on == ducked)
            return;
        ducked = on;
        world.duckFilm(on ? kDuck : 1.0);
    }

    void refreshMics() {
        micsAsked = true;
        pool.start([this] {
            const auto found = VoiceEngine::microphones();
            QMetaObject::invokeMethod(q, [this, found] { setMics(found); }, Qt::QueuedConnection);
        });
    }

    void setMics(const std::vector<VoiceEngine::Device>& found) {
        micsAsked = true;
        const auto entry = [](const QString& id, const QString& label) {
            return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("label"), label}};
        };
        QVariantList list{entry({}, Voice::tr("Windows default"))};
        const QString chosen = Settings::instance()->microphone();
        bool present = chosen.isEmpty();
        for (const auto& mic : found) {
            const QString id = QString::fromStdString(mic.id);
            present = present || id == chosen;
            list << entry(id, QString::fromStdString(mic.label));
        }
        if (!present) // still the user's choice; used again once it is plugged in
            list << entry(chosen, Voice::tr("Your chosen microphone (not connected)"));
        if (list == mics)
            return;
        mics = list;
        emit q->devicesChanged();
    }

    void muteChanged() {
        engine.setMuted(!active || muted());
        announce();
        emit q->changed();
    }
};

Voice::Voice(VoiceWorld world, QObject* parent) : QObject(parent), d(new Private(this, std::move(world))) {
    d->pool.setMaxThreadCount(1);
    d->pool.setExpiryTimeout(5000);
    d->tick.setTimerType(Qt::CoarseTimer);
    d->keyTail.setSingleShot(true);
    d->alone.setSingleShot(true);
    d->unanswered.setSingleShot(true);
    connect(&d->tick, &QTimer::timeout, this, [this] { d->onTick(); });
    connect(&d->keyTail, &QTimer::timeout, this, [this] { d->held = false; d->muteChanged(); });
    connect(&d->alone, &QTimer::timeout, this, [this] { d->end(tr("The call ended because nobody else is here.")); });

    connect(&d->unanswered, &QTimer::timeout, this, [this] {
        if (!d->active || d->answered || d->peers != Private::Peers::Legacy)
            return;
        d->answered = true; // once in a call is enough
        d->world.toast(tr("No answer yet. The Android app can't make voice calls."), QStringLiteral("info"));
    });

    const Settings* s = Settings::instance();
    const auto options = [this] {
        if (d->wanted != Private::Mode::Off)
            d->engine.setOptions(d->options());
    };
    connect(s, &Settings::voiceVolumeChanged, this, options);
    connect(s, &Settings::voiceThresholdChanged, this, options);
    connect(s, &Settings::microphoneChanged, this, options);
    connect(s, &Settings::audioDeviceChanged, this, options);
    connect(s, &Settings::noiseSuppressionChanged, this, options);
    connect(s, &Settings::echoCancellationChanged, this, options);
    connect(s, &Settings::pushToTalkChanged, this, [this] { d->held = false; d->muteChanged(); });

    // Sound threads must be gone before the process takes their libraries away.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        d->active = d->testing = false;
        d->wanted = Private::Mode::Off;
        d->tick.stop();
        d->pool.waitForDone();
        d->engine.stop();
    });
    d->look();
}

Voice::~Voice() {
    d->wanted = Private::Mode::Off;
    d->pool.waitForDone();
    d->engine.stop();
}

void Voice::roomChanged() { d->look(); }

void Voice::receive(const QString& pid, const QByteArray& frame) {
    const std::string from = pid.toStdString();
    if (!d->active || frame.size() < 3 || !d->known.contains(from))
        return;
    const auto* p = reinterpret_cast<const uint8_t*>(frame.constData());
    d->engine.pushPacket(from, static_cast<uint16_t>((p[0] << 8) | p[1]), p + 2, static_cast<size_t>(frame.size()) - 2);
}

void Voice::receiveLegacy(const QByteArray& pcm) {
    if (d->active && d->peers == Private::Peers::Legacy) {
        d->answered = true;
        d->engine.pushPcm({}, std::vector<uint8_t>(pcm.begin(), pcm.end()));
    }
}

void Voice::legacyCall(bool on) {
    d->legacyCalling = on;
    d->answered = d->answered || on;
    // 1.x has one call for both ends: when one hangs up, it is over.
    if (!on && d->active && d->peers == Private::Peers::Legacy)
        d->end(tr("Your friend ended the call."));
    d->look();
}

bool Voice::available() const { return d->peers != Private::Peers::None; }
QString Voice::why() const { return d->why; }
bool Voice::active() const { return d->active; }
bool Voice::someoneCalling() const { return d->someoneCalling; }
bool Voice::muted() const { return d->muted(); }
bool Voice::talking() const { return d->talking; }
double Voice::level() const { return d->level; }
bool Voice::testing() const { return d->testing; }

QVariantList Voice::microphones() const {
    if (!d->micsAsked)
        d->refreshMics();
    return d->mics;
}

void Voice::setMuted(bool on) {
    if (d->userMuted == on)
        return;
    d->userMuted = on;
    d->muteChanged();
}

void Voice::setTesting(bool on) {
    if (!on && !d->active)
        d->setProblem({}); // it was about the test; a call will find out for itself
    if (d->testing == on)
        return;
    d->testing = on;
    d->apply();
    emit changed();
}

void Voice::start() {
    if (d->active)
        return;
    d->look();
    if (!available()) {
        d->world.toast(d->why, QStringLiteral("info"));
        return;
    }
    d->active = true;
    d->answered = d->legacyCalling;
    d->announced = false;
    d->someoneCalling = false;
    d->connectEngine();
    d->apply();
    d->announce(); // at once if the engine already runs
    emit changed();
}

void Voice::stop() {
    d->end({});
}

void Voice::pushToTalk(bool held) {
    if (!Settings::instance()->pushToTalk())
        return;
    if (held) {
        d->keyTail.stop();
        if (!d->held) {
            d->held = true;
            d->muteChanged();
        }
    } else if (d->held && !d->keyTail.isActive()) {
        d->keyTail.start(kKeyTailMs);
    }
}

// ---------------------------------------------------------------- the real room
#ifndef VOICE_WITHOUT_APP // the tests bring their own

#include "App.h"
#include "MpvPlayer.h"
#include "Session.h"
#include "sync/sync_session.h"

namespace {
SyncSession* core() { return Session::instance()->core(); }

VoiceWorld realWorld() {
    VoiceWorld w;
    w.inRoom = [] { return Session::instance()->active() && core(); };
    w.reconnecting = [] { return Session::instance()->state() == u"reconnecting"; };
    w.roster = [] {
        std::vector<VoiceWorld::Person> people;
        if (core())
            for (const auto& e : core()->roster())
                people.push_back({e.pid, e.self, e.v2, e.away, e.inCall});
        return people;
    };
    w.selfPid = [] { return core() ? core()->selfPid() : std::string(); };
    w.sendCall = [](bool on, bool muted) { if (core()) core()->sendCall(on, muted); };
    w.sendVoice = [](const std::vector<uint8_t>& frame) { if (core()) core()->sendVoice(frame); };
    w.sendLegacyCall = [](bool on) { if (core()) core()->sendLegacyCall(on); };
    w.sendLegacyVoice = [](const std::vector<uint8_t>& pcm) { if (core()) core()->sendLegacyVoice(pcm); };
    w.speaking = [](const QStringList& pids) { Session::instance()->setSpeaking(pids); };
    w.toast = [](const QString& text, const QString& kind) { App::instance()->toast(text, kind); };
    w.duckFilm = [](double factor) { MpvPlayer::instance()->setDuck(factor); };
    w.engine = [] { return std::make_unique<VoiceEngine>(); };
    return w;
}
}

Voice* Voice::instance() {
    static Voice* voice = [] {
        auto* v = new Voice(realWorld());
        auto* session = Session::instance();
        connect(session, &Session::rosterChanged, v, &Voice::roomChanged);
        connect(session, &Session::stateChanged, v, &Voice::roomChanged);
        connect(session, &Session::voicePacket, v, &Voice::receive);
        connect(session, &Session::legacyVoice, v, &Voice::receiveLegacy);
        connect(session, &Session::legacyCall, v, &Voice::legacyCall);
        return v;
    }();
    return voice;
}

Voice* Voice::create(QQmlEngine*, QJSEngine*) {
    auto* s = instance();
    QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership);
    return s;
}

#endif
