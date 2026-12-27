# SyncPlay 2 — architecture

SyncPlay 2 is a rewrite of the Windows app. It keeps every feature of 1.3.2
(see `feature-inventory.md`) and talks to 1.x and Android peers.

## Stack
| Part | Choice | Why |
|---|---|---|
| UI | Qt 6.11 Quick (QML), own controls, Direct3D 11 | GPU scene, real blur over video, right-to-left text, screen readers, DPI |
| Playback | libmpv 0.42+ (LGPL build), `render_d3d11.h`, `gpu-next` | Draws straight into a texture on Qt's own device: no CPU copies. Keeps mpv's formats, seeking and subtitles |
| Session | today's C++ sync/relay core + new transports | Proven by the session tests; wire format stays compatible |
| Transports | WebSocket (LAN / direct) and WebRTC data channel (internet) | The data channel gets through most routers and is encrypted |
| Voice | Opus + speexdsp + miniaudio | Small, clear, group calls |
| Storage | JSON settings, JSON-lines chat history, poster cache | Nothing to migrate or corrupt as one blob |

## Layout
```
core/ network/ sync/     portable session core (no Qt). Shared style with 1.x
src/app/                 main, App, Settings, window, single instance, links
src/player/              MpvPlayer, VideoItem (render thread), thumbnails
src/session/             Session, ChatModel, PeerModel, Control: Qt side of the core
src/voice/               capture, echo/noise, Opus, mixer (no Qt)
src/library/             recents, posters, OpenSubtitles
src/platform/            taskbar, media keys, file associations, updates, crash dumps
qml/                     module "SyncPlay": theme/ controls/ screens/ shaders/
tests/                   session_tests (loopback), player_tests, ui shots
```

## Rules for all code
1. **Threads.** QObjects live on the GUI thread. libdatachannel, mpv and miniaudio
   callbacks only queue work to it. mpv's render API is used on Qt's render thread only.
   Never block the GUI thread: no file hashing, network, or `mpv_command` that waits.
   Use `mpv_command_async` / `mpv_set_property_async` for anything that can stall.
2. **UI never touches mpv or the session core.** It uses the singletons below.
   Play/pause/seek/speed from the UI always go through `Control`, which decides
   between local playback and asking the host.
3. **Wire compatibility.** Never change or remove a 1.3.2 message or field. New
   things are new optional fields or new message types that old peers ignore; peers
   announce support in `join` as `caps`. Every addition is documented in
   `docs/05-signaling-protocol.md` in the same change.
4. **Trust nothing from peers**: sizes, names, URLs, counts, JSON types. Links and
   streams need the user's consent. Names from peers never become paths. Text from
   peers is shown as plain text or through the one escaping helper, never as raw HTML.
5. **Errors are sentences** that say what happened and what to do next.
6. **Idle costs nothing.** Paused with no animation = no frames rendered. Timers stop
   when nothing needs them.
7. **Strings** use plain words, sentence case, `qsTr()`. No jargon in the UI.
8. Comments explain why, briefly. Match the existing style of the file.

## Test runs
- Test runs must set `SYNCPLAY_TEST=1`. It: uses `SYNCPLAY_DATA_DIR` for all data,
  keeps the window off-screen without focus or taskbar button, silences audio (`ao=null`),
  skips the single-instance check, file associations, link registration, update checks,
  router changes and public network lookups. No test may steal focus or make sound.
- With it, `SYNCPLAY_SHOT=<out.png>` saves the window and quits, and `--ui=...` puts the app into a
  state first: see `qml/screens/TestDriver.qml`.
