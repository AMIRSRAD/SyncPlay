# 01 — Architecture Overview

## What SyncPlay is

A Windows video player that keeps a film in step for several people. One person **hosts** a room.
The others are **guests**, and their films follow the host's. There is no server of our own: the room
is a small server inside the host's app.

What crosses the wire is play state, chat, files, voice and, if a guest asks for it, the host's film.
Everybody else plays their own copy or the same web link.

## The parts

```text
 qml/                      what you see. Talks only to the QML singletons below.
   |
 src/app  src/player  src/session  src/library  src/platform  src/ui      Qt
   |          |            |
   |        libmpv       sync/      SyncSession, SyncManager              no Qt
   |      (Direct3D 11)    |
   |                     network/   server, client, encryption, roads     no Qt
   |                       |
   +------------------- core/       small helpers                         no Qt
                         src/voice/ microphone, echo, Opus, mixing        no Qt
```

- `core/`, `network/`, `sync/` and `src/voice/` are the static library `syncplay_core`. It knows
  nothing about Qt or mpv, and the tests use it without a window.
- `SyncSession` drives the film through the abstract `PlaybackController`
  (`core/playback_controller.h`). In the app that is `MpvPlayer`; the tests use a pretend player.
- QML sees `App`, `Settings`, `Player`, `Control`, `Session`, `Voice`, `Library` and `Theme`.
  `Control` is the only way the interface plays, pauses, jumps or changes speed: it knows whether to
  act, to tell everybody, or to ask the host.

## Host and guests

| | Host | Guest |
|---|---|---|
| Server | runs `SignalingServer`; its own client joins it over loopback | none |
| Film | leads. Sends `state` on every change, every 1 s while playing, every 5 s while paused | follows. Corrects its speed, or jumps |
| Play, pause, jump, speed | acts, then tells everybody | sends an `intent`; the host carries it out if guests may control |
| Room settings | who may control, waiting for everyone, removing people, new code | ready or not |
| Leaving | ends the room | the others stay |

A room has at most 64 guests. How films are kept in step is in
[04-sync-algorithm.md](04-sync-algorithm.md).

## Ways into a room

A guest tries every way it knows at the same time and keeps the first that lets it in
(`SignalingClient`). After a drop it tries again, waiting 1 to 10 s in between.

| Road | How | Needs |
|---|---|---|
| `lan` | WebSocket to the host's private address | the same network, and the Windows firewall open |
| `direct` | WebSocket to the host's public address | a port forwarded on the router, by UPnP or by hand |
| `internet` | WebRTC data channel, arranged through public meeting servers | only the code, and two routers that allow it |

- A **code** alone uses the `internet` road, and rooms found on the network.
- An **invite link** (`syncplay://join?...`) carries the private and, if there is one, the public
  address too.
- A **nearby room** was found by UDP broadcast (`lan_discovery`). It can be joined with the code, or by
  a knock that the host answers.
- `address:port CODE` can be typed into the join box as well.

**The internet road.** Both sides derive a topic and a key from the code (scrypt). The host waits at
that topic on two WebTorrent trackers and an MQTT broker, `defaultMeetingServers()` in
`network/rendezvous.cpp`. The guest leaves an encrypted WebRTC offer there, and the host answers. Both
learn their outside address from a STUN server (`defaultStunServers()` in `network/p2p_link.cpp`). Then
the routers are opened from both sides and the connection is direct. There is no relay (TURN), so some
pairs of networks cannot connect.

The host stays connected to the meeting servers while the room is open. A guest who came in this way
stays connected until it leaves or loses the room, because its `P2pGuest` lives as long as the connection.

**Switching it off.** With "Friends on other networks" off (`internetRooms`) neither side contacts the
meeting servers, and the router is not asked for a port.

**Encryption.** The WebRTC channel is encrypted by DTLS, and the two sides check each other's
fingerprint through the sealed notes at the meeting place. A WebSocket between 2.x apps gets its own
layer: a key exchange that proves both know the code (CPace), then AES-256-GCM. See
[05, Encryption](05-signaling-protocol.md#encryption). Connections with 1.x are plain.

## Working with 1.3.x and Android

A 2.x host and guest still speak the 1.x protocol. A 1.x app gets play, pause, jumps, speed, shared
links, text chat, floating emoji and files. It needs an address, so it cannot use a bare code. New
message types go only to peers that said they are 2.x. Voice with a 1.x peer works only when exactly
two people are in the room. Details:
[05, For other implementations](05-signaling-protocol.md#for-other-implementations-android).

## Threads

| Thread | Does |
|---|---|
| GUI thread | QML, all `src/session` models, `SyncSession::tick()`, every decision of the room |
| Scene graph render thread | draws the window, and the film through mpv |
| mpv | reading, decoding, sound |
| Network threads | reading and decrypting; the server answers pings and passes voice and film data on here |
| Disk threads | serving the host's film, shared files, chat history, posters, settings |
| Voice | device callbacks, one worker for all sound processing, one that reopens lost devices |
| Short-lived workers | web requests, file dialogs, folder scans |

- `SyncSession` belongs to the GUI thread. Network events wait in a `TaskQueue` until `tick()` runs.
- `tick()` is not called every frame. `Session` sets a timer for `msUntilTick()` (1 s at most) and is
  woken when something arrives. Without a room there is no timer.
- The GUI thread never waits for mpv, the disk or the network. mpv commands are asynchronous.

## Start and end

`src/app/main.cpp`, in order: crash dumps, single instance (a second start hands its files over and
ends), Qt with Direct3D 11, settings, QML, the first frame, then the files or link from the command
line. The window appears after its first frame is drawn.

On closing, the window goes first, then the library is saved, the others in the room are told, and mpv
ends while Qt's renderer still exists. A watchdog ends the process after 8 s if something hangs.

## Dependencies

| Part | Used for |
|---|---|
| Qt 6.11 (Core, Gui, Qml, Quick, Quick Controls, Svg, Network, Shader Tools, Image Formats) | interface, scene graph, shaders |
| libmpv, LGPL build with `render_d3d11.h` | playing and drawing films |
| libdatachannel | WebSocket server and client, WebRTC data channels |
| OpenSSL | CPace, scrypt, AES-GCM, hashes |
| miniupnpc | asking the router for a port |
| Opus, SpeexDSP, miniaudio | voice |
| nlohmann-json | messages in the Qt-free part |
| yt-dlp | separate program for page links |

Windows itself provides WinHTTP (web requests and meeting servers), DPAPI (secrets), the media panel
and the taskbar.

## Build

The steps are in the [README](../README.md#build-from-source). What the build does:

- The version stands in one place, `project(SyncPlay VERSION ...)` in `CMakeLists.txt`.
- `syncplay_core` and the app are built separately. The QML files are compiled into the exe as the
  module `SyncPlay`, and the shaders are compiled to HLSL during the build.
- `MPV_ROOT` points to the libmpv SDK. `libmpv-2.dll` is copied beside the exe.
- `SYNCPLAY_BUILD_TESTS` adds the tests. `SYNCPLAY_UI_DEMO` builds the interface with made-up content
  from `tests/ui_demo` instead of the real services, for work on the looks.

Useful environment variables:

| Variable | Effect |
|---|---|
| `SYNCPLAY_TEST=1` | loopback only, no router, no meeting servers, window off screen, no sound, data in a temporary folder |
| `SYNCPLAY_DATA_DIR` | another data folder |
| `SYNCPLAY_SHOT=file.png` | saves a picture of the window and quits; `SYNCPLAY_SHOT_MS` sets the delay |
| `SYNCPLAY_TIMING=1` | prints how long each step of the start took |

In test runs `--ui=...` puts the window into a given state (`qml/screens/TestDriver.qml`).

## Data folder

`%APPDATA%\SyncPlay2`

| Name | Content |
|---|---|
| `settings.json` | only what differs from the defaults; `settings.backup.json` is the last good copy |
| `library.json`, `posters\`, `backdrops\` | "Keep watching" |
| `film-delays.json` | sound and subtitle delay of single films, under a fingerprint of the path |
| `chat\` | one file per room, readable text; `chat\pictures` for pictures, 300 MB at most |
| `subtitles\` | downloads from OpenSubtitles, deleted after 60 days |
| `shader-cache\` | compiled shaders of mpv |
| `room.dat` | the open room, encrypted, to reopen it within 10 minutes |
| `outbox\` | pasted pictures on their way, kept for 2 days |
| `update\`, `tools\` | downloaded installer; place for a newer `yt-dlp.exe` |
| `syncplay.log`, `crash-*.dmp` | log if switched on; the newest five crash files |

Qt keeps its cache in `%LOCALAPPDATA%\SyncPlay2\cache`. Files from friends wait in
`%TEMP%\SyncPlay-incoming` until they are accepted, then go to Downloads. Pictures of the film go to
`Pictures\SyncPlay`.

At its first start 2.0 reads `%APPDATA%\SyncPlay\config.json` of 1.x and takes over the name, volume,
subtitle look, room settings, OpenSubtitles key and recent films. It never writes there.
