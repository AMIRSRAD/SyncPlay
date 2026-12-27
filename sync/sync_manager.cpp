#include "sync_manager.h"
#include <cmath>
#include <algorithm>
#include <utility>

SyncManager::SyncManager(PlaybackController* p, Role r)
        : m_player(p), m_role(r) {}

SyncState SyncManager::captureState() const {
    return { m_player->currentTime(), m_player->isPlaying(), m_player->speed(), 0 };
}

void SyncManager::applyState(const SyncState& s, bool allowImmediateSeek) {
    if (!m_player)
        return;

    if (s.playing && OverHereToo(*m_player, s.time))
        return;
    if (s.playing && !m_player->isPlaying())
        m_player->play();
    else if (!s.playing && m_player->isPlaying())
        m_player->pause();

    const double delta = s.time - m_player->currentTime();
    const double tinyDrift = 0.05;
    const double moderateDrift = 0.25;
    const double hardSeek = 1.0;
    const double maxRateAdjust = 0.03;

    if (allowImmediateSeek && std::abs(delta) > tinyDrift) {
        m_player->seek(s.time);
        m_speedCorrection = 0.0;
        m_player->setSpeed(s.speed);
        return;
    }

    if (!s.playing) {
        if (std::abs(delta) > tinyDrift)
            m_player->seek(s.time);
        m_speedCorrection = 0.0;
        m_player->setSpeed(s.speed);
        return;
    }

    if (std::abs(delta) >= hardSeek) {
        m_player->seek(s.time);
        m_speedCorrection = 0.0;
        m_player->setSpeed(s.speed);
        return;
    }

    if (std::abs(delta) <= tinyDrift) {
        m_speedCorrection = 0.0;
        m_player->setSpeed(s.speed);
        return;
    }

    const double normalized = std::clamp(delta / moderateDrift, -1.0, 1.0);
    const double target = normalized * maxRateAdjust;
    m_speedCorrection = (m_speedCorrection * 0.6) + (target * 0.4);
    if (std::abs(m_speedCorrection) < 0.001)
        m_speedCorrection = 0.0;
    m_player->setSpeed(s.speed + m_speedCorrection);
}

void SyncManager::resetCorrection() {
    m_speedCorrection = 0.0;
    m_correcting = false;
    m_measureLanding = false;
    m_starting = true;
    m_movingSinceMs = 0.0;
}

void SyncManager::settle(double speed) {
    if (std::exchange(m_correcting, false))
        setPlayerSpeed(speed);
}

void SyncManager::setPlayerSpeed(double speed) {
    // Every change costs the audio filter a moment; tiny ones are not worth it.
    if (std::abs(m_player->speed() - speed) > 0.0015)
        m_player->setSpeed(speed);
}

bool SyncManager::steer(double target, double mine, double speed, double nowMs) {
    constexpr double kStart = 0.025;       // begin correcting beyond this
    constexpr double kStop = 0.006;        // and stop within this: no hunting around zero
    constexpr double kSeconds = 1.5;       // aim to close the gap in about this long
    constexpr double kMaxRate = 0.03;      // not audible
    constexpr double kFarRate = 0.06;      // for gaps people would notice: get it over with
    constexpr double kFar = 0.2;
    constexpr double kSettleMs = 180.0;    // before that the player's position says little
    constexpr double kJump = 1.0;

    const double delta = target - mine;
    if (m_measureLanding || m_starting) {
        if (m_movingSinceMs <= 0.0)
            m_movingSinceMs = nowMs;
        if (nowMs - m_movingSinceMs < kSettleMs)
            return false;
    }
    if (std::exchange(m_starting, false) && !m_measureLanding && std::abs(delta) > kFar && std::abs(delta) < kJump) {
        // The film has only just begun to move here: a jump now goes unnoticed, being late does not.
        jump(target, speed, nowMs);
        return true;
    }
    if (m_measureLanding) {
        m_measureLanding = false;
        if (std::abs(delta) < 5.0)
            m_seekLead = std::clamp(m_seekLead + (m_secondTry ? 0.7 : 1.0) * delta, 0.0, 3.0);
        // The first jump in a film only shows how long jumps take here. The picture has just moved
        // anyway, so one more at once is better than being visibly late for a quarter of a minute.
        if (!m_secondTry && std::abs(delta) > kFar && std::abs(delta) < 5.0) {
            jump(target, speed, nowMs);
            m_secondTry = true;
            return true;
        }
    }
    if (std::abs(delta) >= kJump) {
        // A stream that cannot keep up would otherwise jump for ever and never play.
        if (nowMs - m_lastJumpMs < m_jumpPauseMs)
            return false;
        m_jumpPauseMs = nowMs - m_lastJumpMs < 30000.0 ? std::min(m_jumpPauseMs * 1.5, 20000.0)
                                                       : 3000.0;
        jump(target, speed, nowMs);
        return true;
    }
    if (m_correcting ? std::abs(delta) < kStop : std::abs(delta) < kStart) {
        m_correcting = false;
        setPlayerSpeed(speed);
        return false;
    }
    m_correcting = true;
    // In proportion to the gap, in steps: the player is not bothered several times a second.
    const double most = std::abs(delta) > kFar ? kFarRate : kMaxRate;
    double rate = std::clamp(delta / kSeconds, -most, most);
    rate = std::round(rate / 0.0025) * 0.0025;
    if (rate == 0.0)
        rate = delta > 0.0 ? 0.0025 : -0.0025;
    setPlayerSpeed(speed * (1.0 + rate));
    return false;
}

void SyncManager::jump(double target, double speed, double nowMs) {
    m_correcting = false;
    m_speedCorrection = 0.0;
    m_lastJumpMs = nowMs;
    m_measureLanding = true;
    m_starting = false;
    m_movingSinceMs = 0.0;
    m_secondTry = false;
    setPlayerSpeed(speed);
    m_player->seek(std::max(0.0, target + m_seekLead * speed));
}

void SyncManager::setRole(Role role) {
    m_role = role;
}

SyncManager::Role SyncManager::role() const {
    return m_role;
}
