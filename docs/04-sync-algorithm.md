# 04 — Synchronization Algorithm

Two layers:
- **`SyncManager`** (`sync/sync_manager.cpp`) — the pure drift-correction math.
- **`SyncSession`** (`sync/sync_session.cpp`) — orchestration: transport, roles,
  broadcast cadence, intents, file verification, chat, voice, file share.

## The wire payload

```cpp
struct SyncState {
    double   time;     // playback position in seconds
    bool     playing;  // play/pause
    double   speed;    // playback rate multiplier
    uint64_t seq;      // monotonic sequence number (ordering + dedup)
};
```

`SyncManager::captureState()` snapshots `{currentTime, isPlaying, speed, 0}` — it
always leaves `seq = 0`; the real sequence number is assigned by
`SyncSession::sendStateNow()` via `++m_localStateSeq`.

## Host broadcast path

`SyncSession::tick()` is called every frame from the main loop. It pumps the
server/client/voice and drives the file-share sender, then — **only if** hosting
**and** `transportConnected` — calls `sendStateNow()` every `m_sendInterval = 1500 ms`
while playing.

`sendStateNow()` captures local state, stamps `seq`, and (gated on
`m_localFile.valid && guestCount > 0`) sends
`sendRelayState(time, playing, speed, seq, rttSeconds()*0.5)` — the trailing
argument is the host's one-way latency estimate (`lat` on the wire).

The host **also** sends immediately on any local control action
(`notifyLocalAction` → `sendStateNow`) and right after a guest joins, so changes
propagate without waiting for the 1500 ms timer.

**Seeks are sent when they land, not when they are requested.** mpv keeps returning the old
`time-pos` until then, so an immediate broadcast carried the wrong position, and a paused
host never sent a correction. The app calls `notifyLocalAction` on
`MPV_EVENT_PLAYBACK_RESTART`. A port whose player reports the target at once can send
immediately.

**While paused the state is repeated every 5 s** (`m_pausedSendInterval`), so a guest that
missed the pause still stops. Nothing is repeated when the duration is unknown: with no
media loaded the player reports 0:00. Some live streams have no duration either, so they
get no repeat.

## Guest apply path

`onRelayState(time, playing, speed, seq, hostLatency)`:
1. Drop if `seq <= m_lastRemoteSeq` (dedup / ordering — no gap detection).
2. **Latency compensation (while playing):** the host captured `time` before the
   packet crossed host → server → us, so its playhead has already advanced. Add the
   estimated transit — `hostLatency` (the host's one-way `lat`) plus the guest's own
   half-RTT. The transit estimate is clamped to ≤ 1 s **first**, and that clamped
   value is *then* multiplied by `speed` before being added to `time` — so the most
   that can be added is `1 s × speed`, not 1 s. A non-positive `speed` on the wire
   falls back to 1.0. The clamp stops a bad estimate injecting a large artificial seek.
3. Record `m_lastRemoteTime` and `m_lastRemoteAt = steady_clock::now()`.
4. Update remote playing/speed bookkeeping (fires Play/Pause/Speed UI actions on change).
5. Decide `allowImmediate` (true only within the 1500 ms post-seek window).
6. If this repeats the paused state already applied, and we are paused and within 1 s of it
   (or still seeking there), stop here. A seek can land slightly off target; correcting
   that on every repeat would never settle.
7. Call `m_sync.applyState(state, allowImmediate)`.

So drift correction now converges to **true** alignment rather than a
latency-offset one.

## RTT / latency measurement

Both peers keep a smoothed round-trip estimate to the relay: `tick()` sends a
`ping` every 2 s, the server echoes `pong` with the original timestamp, and
`SignalingClient::rttSeconds()` maintains an EMA of the measured RTT. The host tags
each `state` with its one-way latency (`rttSeconds() * 0.5` → wire field `lat`);
the guest adds its own half-RTT in step 2 above.

## Drift correction (`SyncManager::applyState`)

Constants: `tinyDrift = 0.05s`, `moderateDrift = 0.25s`, `hardSeek = 1.0s`,
`maxRateAdjust = 0.03` (±3%).

First reconcile play/pause to match `s.playing`. Then `delta = s.time − localTime`
and pick **one** branch:

| Condition | Action |
|---|---|
| `allowImmediateSeek && \|delta\| > 0.05` | **seek** to `s.time`, reset correction, `setSpeed(s.speed)` |
| remote **paused** && `\|delta\| > 0.05` | **seek**, reset, `setSpeed` |
| `\|delta\| >= 1.0` (hardSeek) | **hard seek**, reset, `setSpeed` |
| `\|delta\| <= 0.05` (in sync) | reset correction, `setSpeed(s.speed)` |
| otherwise (`0.05 < \|delta\| < 1.0`) | **soft rate nudge** (below) |

**Soft rate nudge:**
```
normalized      = clamp(delta / 0.25, -1, 1)
target          = normalized * 0.03                 // max ±3%
m_speedCorrection = 0.6*m_speedCorrection + 0.4*target   // EMA, dead-zoned < 0.001
setSpeed(s.speed + m_speedCorrection)
```
Positive `delta` (remote ahead) → speed local playback up to catch up, converging,
then snap back to exact speed once within `tinyDrift`. `m_speedCorrection` is reset
to 0 in every non-soft branch, so it never runs away. Recovering a 0.25 s gap at full
±3% takes on the order of ~8 s.

## Stalls, reloads and buffering

Three cases where the plain "host is authoritative, guests follow" loop produces the
wrong result on network sources. A port must handle all three.

**A buffering guest stops applying corrections.** While mpv reports `paused-for-cache`,
the guest records incoming `state` but does not act on it. Seeking a starved cache
throws away the little that was buffered and forces another rebuffer, which loops for as
long as the connection stays slow. When the cache recovers, one catch-up seek runs
(`resyncToLastKnownState`). The peer also broadcasts `buffering` so everyone else can
show *"X is buffering"* rather than watching them silently fall behind.

**The host stops broadcasting while its own stream reloads.** mpv reports position 0
during a reload, and sending that as authoritative state hard-seeks every guest back to
0:00 before snapping them forward seconds later. `setStateBroadcastSuppressed(true)`
blacks out `state` for the duration; guests keep playing undisturbed and resync from the
first real state afterwards.

**A guest resyncs immediately after loading a shared stream.** Accepting an `open_url`
starts playback at 0:00, and a *paused* host repeats its state only every 5 s (not at all
up to 1.3.1) — so without this the guest sits at the start while the host is an hour in. `resyncToLastKnownState` applies
the newest state received, extrapolated forward by the elapsed time if the host was
playing, with an immediate (non-gradual) seek.

## Guest control intents

Guest UI actions don't touch its own mpv. `requestPlay/Pause/Seek/SeekDelta/Speed`
→ `sendControlIntent` → `sendRelayIntent(action, value)`. Seeks first arm
`m_allowImmediateSeekUntil = now + 1500 ms` so the host's echoed state is hard-applied.

Host `onRelayIntent` → `applyControlIntent` (gated on `hosting && m_allowGuestControl
&& m_localFile.valid`): executes play/pause/seek/seek_delta/speed, dispatches a UI
action, then `sendStateNow()` to rebroadcast the authoritative result. `seek` and
`seek_delta` return early instead: their state is sent when the seek lands (see above).
Speed is limited to 0.25–4 and seek targets to 0 or more. Unknown actions are ignored. `m_allowGuestControl` lets the host lock out guest control.

## Clock handling

There is still no NTP-style absolute clock sync, but transmission latency **is**
now compensated: the guest extrapolates the host's playhead by the estimated
transit time (host one-way `lat` + guest half-RTT) before applying `state` (see the
guest-apply path above). What remains uncompensated is the up-to-1500 ms host send
interval, which the soft rate loop closes for drift between 0.05 s and 1.0 s.

A separate, display-only extrapolation: `syncDriftSeconds()` advances
`m_lastRemoteTime` by `(now − m_lastRemoteAt) * remoteSpeed` while the remote is
playing, to estimate live drift for `syncConfidenceText()`:

| Estimated drift | Label |
|---|---|
| < 0.12 s | Synced |
| < 0.75 s | Drifting |
| otherwise | Resyncing |

This estimate drives the UI chip only — `applyState` uses the raw `s.time` at receive.

## File-identity verification

Before state flows, peers exchange `FileInfo { size, duration, hash }`. The host
sends via `sendRelayFile` when a guest is present; the guest verifies in
`updateFileVerification`: size match **and** non-empty hash match **and** duration
within 0.5 s. The hash is `computePartialHashHexUtf8` — SHA-1 of the **first 2 MB**.
Host requires only `m_localFile.valid` to broadcast.

**Network streams** verify by URL identity instead of content hash: a URL source is
recorded as `size = 1`, `hash = "url:<the-url>"`, so two peers on the same shared
URL match. The shared URL is delivered by the host-only `open_url` message (with a
guest consent prompt) and re-sent to late joiners.

## Reconnect resync

On an unexpected disconnect the client auto-rejoins with backoff (see
[03-subsystem-map.md](03-subsystem-map.md)). When the host's connection comes back
(`onConnectionStateChanged` while hosting + joined) it re-pushes file info and current
state, so guests resync automatically after a blip. The shared URL is not re-sent then:
guests already have it, and it goes out whenever the guest count grows.

## Two-peer assumptions

The model assumes exactly host + 1 guest: a single `m_lastRemoteSeq`, a single
remote file, and `voiceAvailable()` requires `m_relayHostOnline && m_relayGuestCount == 1`.
The relay server can hold multiple guests, but the sync/voice bookkeeping is built
for one.

## Dead / vestigial code

- Guest-originated state is unreachable: `sendStateNow()` early-returns when
  `!m_hostingSession`.

## Tuning constants (in `sync_session.h`)

| Field | Value | Meaning |
|---|---|---|
| `m_sendInterval` | 1500 ms | host state broadcast period (while playing) |
| `m_pausedSendInterval` | 5000 ms | host state repeat period (while paused) |
| `m_pingInterval` | 2000 ms | RTT ping cadence (both sides) |
| `m_allowImmediateSeekWindow` | 1500 ms | guest snap-seek window after a local seek |
| `m_shareChunkSize` | 32 KB | file-share chunk size |
| `m_shareMaxBytes` | 2 GB | max shared-file size |
