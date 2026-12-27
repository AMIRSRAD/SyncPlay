#include "Control.h"

#include <QFileInfo>
#include <QUrl>
#include <algorithm>
#include <cmath>

#include "App.h"
#include "ChatText.h"
#include "MpvPlayer.h"
#include "Session.h"
#include "Settings.h"
#include "sync/sync_session.h"

namespace {
constexpr int kSeekEvery = 100;    // ms; a held key must not flood the player or the host
constexpr int kSeekLasts = 4000;   // a seek that never lands stops counting after this
constexpr int kScrubEnds = 1500;   // dragging without a final seek()
constexpr int kSkipsAddUp = 800;   // quick presses in one direction are one skip

MpvPlayer& player() { return *MpvPlayer::instance(); }
Session& session() { return *Session::instance(); }

// The player may offer quick keyframe seeks for dragging; exact ones work too, only slower.
template <class P>
void quickSeek(P& p, double t) {
    if constexpr (requires { p.scrub(t); })
        p.scrub(t);
    else
        p.seek(t);
}

// "+15 s", "\u22121 min 30 s"
QString skipText(double seconds) {
    const QString sign = seconds < 0 ? QStringLiteral("\u2212") : QStringLiteral("+");
    const double s = std::abs(seconds);
    if (s < 60)
        return Control::tr("%1 s").arg(sign + QString::number(s, 'g', 3));
    const int whole = int(std::lround(s));
    const QString minutes = sign + QString::number(whole / 60);
    return whole % 60 ? Control::tr("%1 min %2 s").arg(minutes).arg(whole % 60) : Control::tr("%1 min").arg(minutes);
}
} // namespace

Control::Control(QObject* parent) : QObject(parent) {}

Control* Control::instance() {
    static auto* s = new Control;
    s->setup();
    return s;
}

Control* Control::create(QQmlEngine*, QJSEngine*) {
    auto* s = instance();
    QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership);
    return s;
}

void Control::setup() {
    if (std::exchange(m_ready, true))
        return;
    m_seekTimer.setSingleShot(true);
    connect(&m_seekTimer, &QTimer::timeout, this, &Control::sendSeek);
    m_scrubTimer.setSingleShot(true);
    connect(&m_scrubTimer, &QTimer::timeout, this, [this] {
        if (m_scrub >= 0 && m_lastScrub.elapsed() < kScrubEnds) {
            quickSeek(player(), std::exchange(m_scrub, -1.0));
            m_scrubTimer.start(kScrubEnds);
            return;
        }
        m_scrub = -1.0;
        session().setScrubbing(false); // let go outside the bar: we stay where the film is now
    });
    m_answerTimer.setSingleShot(true);
    m_answerTimer.setInterval(3000);
    connect(&m_answerTimer, &QTimer::timeout, this, &Control::answerDue);
    auto* p = MpvPlayer::instance();
    connect(p, &MpvPlayer::seekLanded, this, &Control::landed);
    connect(p, &MpvPlayer::fileLoaded, this, [this] { m_failed = m_askedSeek = false; m_target = -1.0; });
    connect(p, &MpvPlayer::failed, this, [this] { m_failed = true; });
    connect(p, &MpvPlayer::playingChanged, this, [this] {
        if (m_asked && player().isPlaying() == m_askedPlaying)
            m_asked = false;
    });
}

bool Control::asGuest() const {
    // While the connection is down the guest's own player obeys, as it did in 1.x.
    return session().active() && !session().isHost() && session().state() == u"together" && session().core();
}

bool Control::allowed() {
    if (!asGuest() || session().canControl())
        return true;
    if (!m_lockedToast.isValid() || m_lockedToast.elapsed() > 2000) {
        m_lockedToast.start();
        App::instance()->toast(tr("%1 has locked the controls. Ask in the chat to pause or skip.").arg(session().hostName()),
                               QStringLiteral("info"));
    }
    return false;
}

// ---------------------------------------------------------------- waiting for the host

double Control::hostPlace() { return player().currentTime() - session().core()->syncDriftSeconds(); }

void Control::ask() { m_answerTimer.start(); }

// The host's film is nearer to where it was asked to go than to where it would be by now anyway.
bool Control::seekAnswered() const {
    const double jump = m_seekTo - m_seekFrom;
    const double ran = player().isPlaying() ? m_seekAsked.elapsed() / 1000.0 * player().speed() : 0.0;
    const double moved = hostPlace() - m_seekFrom - ran;
    return std::abs(jump) < 0.5 || (jump > 0 ? moved > jump / 2 : moved < jump / 2);
}

void Control::answerDue() {
    const bool play = std::exchange(m_asked, false), seek = std::exchange(m_askedSeek, false),
               speed = std::exchange(m_askedSpeed, false);
    if (!asGuest())
        return;
    // Small corrections move the speed by some percent, so the nearer one counts here too.
    const bool answered = (!play || player().isPlaying() == m_askedPlaying) && (!seek || seekAnswered()) &&
                          (!speed || std::abs(player().speed() - m_speedTo) <= std::abs(player().speed() - m_speedFrom));
    if (!answered)
        App::instance()->toast(tr("%1 has not answered. Their connection may be slow, or they have locked the controls.")
                                       .arg(session().hostName()), QStringLiteral("info"));
}

// ---------------------------------------------------------------- play and pause

void Control::toggle() {
    const bool on = m_asked ? m_askedPlaying : player().isPlaying();
    if (!asGuest() && m_failed) { // a lost stream cannot be unpaused, only fetched again
        play();
        return;
    }
    setPlaying(!on);
}

void Control::play() { setPlaying(true); }
void Control::pause() { setPlaying(false); }

void Control::setPlaying(bool on) {
    if (session().active() && session().isHost() && session().cancelCountdown() && !on)
        return; // it had not started yet; "play" means do not wait for the count
    if (asGuest()) {
        if (!allowed())
            return;
        m_asked = true;
        m_askedPlaying = on;
        ask();
        if (on)
            session().core()->requestPlay();
        else
            session().core()->requestPause();
        return;
    }
    if (on && m_failed) {
        m_failed = false;
        player().retry();
        return;
    }
    if (on)
        player().play(); // from the start when the film has ended
    else
        player().pause();
    if (session().core() && session().isHost())
        session().core()->notifyLocalAction();
}

double Control::target() const {
    if (m_target >= 0 && m_targetSince.isValid() && m_targetSince.elapsed() < kSeekLasts)
        return m_target;
    return player().currentTime();
}

void Control::seek(double seconds) {
    // Without a film our 0:00 says nothing, and a guest would send the whole room there.
    if (!std::isfinite(seconds) || !player().hasMedia() || !allowed())
        return;
    m_scrub = -1.0;
    m_scrubTimer.stop();
    goTo(seconds);
}

void Control::seekBy(double seconds) {
    if (!std::isfinite(seconds) || seconds == 0.0 || !player().hasMedia() || !allowed())
        return;
    const bool more = m_skipSince.isValid() && m_skipSince.elapsed() < kSkipsAddUp && (m_skipped > 0) == (seconds > 0);
    m_skipped = more ? m_skipped + seconds : seconds;
    m_skipSince.start();
    emit player().osd(skipText(m_skipped));
    goTo(target() + seconds);
}

void Control::goTo(double seconds) {
    const double length = player().duration();
    m_target = std::max(0.0, length > 0 ? std::min(seconds, length) : seconds);
    m_targetSince.start();
    if (!m_lastSent.isValid() || m_lastSent.elapsed() >= kSeekEvery)
        sendSeek();
    else if (!m_seekTimer.isActive())
        m_seekTimer.start(int(kSeekEvery - m_lastSent.elapsed()));
}

void Control::sendSeek() {
    if (m_target < 0)
        return;
    m_lastSent.start();
    if (asGuest()) {
        if (!std::exchange(m_askedSeek, true)) {
            m_seekFrom = hostPlace();
            m_seekAsked.start();
        }
        m_seekTo = m_target;
        ask();
        // The place itself, not "10 seconds on": the host may still be on its way from the last jump.
        session().core()->requestSeek(m_target);
        return;
    }
    player().seek(m_target); // the others hear of it when it lands (Session, seekLanded)
    session().setScrubbing(false);
}

void Control::landed() {
    // The host has jumped there, whatever happens to his film afterwards.
    if (m_askedSeek && std::abs(player().currentTime() - m_seekTo) < std::abs(m_seekTo - m_seekFrom) / 2)
        m_askedSeek = false;
    if (m_target < 0 || m_seekTimer.isActive() || player().isSeeking())
        return;
    if (std::abs(player().currentTime() - m_target) < 2.0)
        m_target = -1.0;
}

void Control::scrub(double seconds) {
    // A guest's film moves only when the host agrees; the seek bar shows its pictures meanwhile.
    if (!std::isfinite(seconds) || asGuest())
        return;
    const double length = player().duration();
    m_scrub = std::max(0.0, length > 0 ? std::min(seconds, length) : seconds);
    const bool soon = m_lastScrub.isValid() && m_lastScrub.elapsed() < 60;
    session().setScrubbing(true);
    m_lastScrub.start();
    if (soon) {
        if (!m_scrubTimer.isActive() || m_scrubTimer.remainingTime() > 60)
            m_scrubTimer.start(60);
        return;
    }
    quickSeek(player(), std::exchange(m_scrub, -1.0));
    m_scrubTimer.start(kScrubEnds);
}

void Control::setSpeed(double speed) {
    if (!std::isfinite(speed) || !allowed())
        return;
    speed = std::clamp(speed, 0.25, 4.0);
    if (player().hasMedia())
        emit player().osd(tr("%1x").arg(QString::number(speed, 'g', 3)));
    if (asGuest()) {
        if (!std::exchange(m_askedSpeed, true))
            m_speedFrom = player().speed();
        m_speedTo = speed;
        ask();
        session().core()->requestSpeed(speed);
        return;
    }
    player().setSpeed(speed);
    Settings::instance()->setSpeed(speed);
    if (session().core() && session().isHost())
        session().core()->notifyLocalAction();
}

void Control::open(const QString& given) {
    QString text = ChatText::unwrapped(given); // quotes come from "Copy as path" in Explorer
    if (text.isEmpty())
        return;
    // An invitation, not a film: asks first. Also in the middle of a pasted message.
    if (text.startsWith(u"syncplay:", Qt::CaseInsensitive) || text.contains(u"syncplay://", Qt::CaseInsensitive)) {
        App::instance()->openArguments({ChatText::inviteIn(text)});
        return;
    }
    if (const QUrl url(text); url.isLocalFile())
        text = url.toLocalFile();
    if (text.startsWith(u"www.", Qt::CaseInsensitive) && !QFileInfo::exists(text))
        text.prepend(QStringLiteral("https://"));
    m_target = -1.0;
    m_failed = false;
    session().ownMediaChosen();
    ++m_opens;
    player().open(text);
    // Session tells the room when it has loaded, so a broken link bothers nobody else.
    if (session().active() && !session().isHost() && text.contains(QStringLiteral("://")))
        App::instance()->toast(tr("This plays on your screen only. %1 chooses the film for everyone; send the link in the chat to suggest it.")
                                       .arg(session().hostName()), QStringLiteral("info"));
}
