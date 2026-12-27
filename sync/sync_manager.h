#pragma once
#include "sync_state.h"
#include "../core/playback_controller.h"

// Our copy of the film is over and the host is past that place too: their version is longer, or
// their last word was still on its way. play() would begin the film again.
inline bool OverHereToo(const PlaybackController& mine, double hostTime) {
    const double end = mine.duration() - 0.5;
    return mine.duration() > 1.0 && !mine.isPlaying() && mine.currentTime() >= end && hostTime >= end;
}

class SyncManager {
public:
    enum class Role { Host, Guest };

    SyncManager(PlaybackController* player, Role role);

    SyncState captureState() const;
    // 1.x hosts: one correction per state message.
    void applyState(const SyncState& state, bool allowImmediateSeek = false);

    // 2.x hosts: called often while playing. `target` and `mine` are positions at this moment,
    // both smoothed. Small differences are closed by playing a little faster or slower, large
    // ones by a jump. Returns true when it jumped.
    bool steer(double target, double mine, double speed, double nowMs);
    // Go to where the host is, allowing for the time the seek itself takes.
    void jump(double target, double speed, double nowMs);
    // Back to the room's speed: the correction cannot be followed at the moment.
    void settle(double speed);
    // Forget the correction (after a jump, a pause, a new film).
    void resetCorrection();

    void setRole(Role role);
    Role role() const;

private:
    void setPlayerSpeed(double speed);

    PlaybackController* m_player;
    Role m_role;
    double m_speedCorrection = 0.0;

    bool m_correcting = false;
    double m_lastJumpMs = -1e9;
    double m_jumpPauseMs = 3000.0; // grows while jumps do not help
    // How late jumps land: seeking takes time, and the host plays on meanwhile.
    double m_seekLead = 0.06;
    bool m_measureLanding = false;
    bool m_starting = true;         // playback has just begun: no position compared yet
    double m_movingSinceMs = 0.0;   // since when the player moves, after a jump or a start
    bool m_secondTry = false; // the last jump corrected the one before it
};
