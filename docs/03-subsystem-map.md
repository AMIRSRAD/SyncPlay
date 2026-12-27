# 03 — Subsystem Map

What each folder and file is for. Search for the symbol names; line numbers are left out because they
go stale. Most headers begin with a comment that says more than this page.

## `sync/` — the session

The heart of watching together. No Qt, no mpv.

| File | |
|---|---|
| `sync_session.*` | `SyncSession`: hosting, joining, state, intents, chat, file check, sending files. The part every peer understands since 1.x |
| `sync_session_v2.cpp` | the 2.0 part of the same class: `parseJoinText`, the roads into a room, people, waiting for everyone, countdown, chat extras, the host's film |
| `sync_manager.*` | `SyncManager`: what to do about a difference. `steer()` for 2.x hosts, `applyState()` for 1.x hosts |
| `timing.h` | `ClockSync` (the host's clock seen from here) and `Playhead` (smooths positions) |
| `sync_state.h` | `SyncState`, the content of a `state` message |

- `SyncSession` is used from one thread. `tick()` does the work, `msUntilTick()` says when it wants to be
  called next, and `wake` fires when something arrives earlier. All callbacks run inside `tick()`.
- **Reconnecting.** Once a guest has been let in, a lost connection is tried again with 1 to 10 s in
  between. After joining again it follows the host's next `state` by a jump. A guest that was never let in
  gets an error instead. A 2.x peer that drops keeps its place in the list of people for 60 s.
- **Names of received files** go through `sanitizeShareFileName` and `resolveSharePath`. See
  [06, item 1](06-findings-and-issues.md#1-file-names-from-other-people).

## `network/` — connections

| File | |
|---|---|
| `signaling_server.*` | `SignalingServer`: the room, in the host's app. Codes, who may do what, limits, knocks, passing messages on |
| `signaling_client.*` | `SignalingClient`: one person's connection to a room. Tries all roads at once and keeps the first |
| `link.*` | `Link`: one connection, whatever carries it. Encryption, order of importance, large messages in pieces |
| `secure_channel.*`, `cpace.*` | the encrypted layer over a WebSocket between 2.x peers |
| `crypto_box.*` | the few cryptographic functions needed, all from OpenSSL |
| `rendezvous.*` | `Rendezvous`: the notice board on public meeting servers (MQTT and WebTorrent trackers) |
| `p2p_box.*` | what is written on that board: sealed, padded, protected against replay |
| `p2p_link.*` | `P2pHost`, `P2pGuest`: WebRTC data channels through home routers, and the choice of a STUN server |
| `wss_client.*` | WebSocket client on WinHTTP for the meeting servers |
| `lan_discovery.*` | `LanAnnouncer`, `LanBrowser`: rooms on the same network, by UDP |
| `range_server.*` | host side of "watch the host's film" |
| `remote_file.cpp`, `remote_source.h` | guest side of it |
| `room_code.h` | the form of a code |
| `worker_loop.h` | one thread with tasks and timers |

`Link` has five lanes: control, voice, chat, film data and shared files. A lane further down waits while
there is something above it, so a large file never holds up a pause.

The protocol is described in [05-signaling-protocol.md](05-signaling-protocol.md).

**Invite links.** `SyncSession` builds and reads them (`parseJoinText`). `Links::parseInvite` recognises
one on the command line, which is how a clicked link arrives. Such a link never joins by itself: the user
is asked first (`Dialogs.qml`).
`ShellTools` registers `syncplay://` for the current user, and so does the installer.

## `core/` — small helpers

| File | |
|---|---|
| `playback_controller.h` | the player as the session sees it |
| `task_queue.h`, `serial_worker.h` | tasks for the owning thread; jobs in order on a thread of their own |
| `rate_limit.h` | how much one sender may send |
| `media_hash.*`, `sha1.h` | SHA-1 of the first 2 MB, the identity of a film |
| `port_mapping.*` | asks the router for a port (UPnP), renews it and gives it back |
| `network_watch.*` | tells when the network of this computer changes |
| `net_proxy.*` | the app-wide proxy |
| `json_utils.h`, `string_utils.h`, `utf.*`, `base64.h` | text without surprises. Paths always go through `utf.h`, so names outside the Windows code page work |
| `logging.h` | the log file |
| `test_mode.h` | `TestMode()` and `DataFolder()` |

Files here that nothing uses any more are listed in [06](06-findings-and-issues.md#unused-code).

## `src/session/` — the room for the interface

| Class | |
|---|---|
| `Session` | the Qt face of `SyncSession`: code, state, texts, invites, knocks, reopening a room |
| `Control` | the only way to play, pause, jump, change speed or open something |
| `ChatModel` | the chat as a list. `ChatHistory` stores it, `ChatPictures` checks and rewrites pictures, `ChatText` turns text into safe markup |
| `PeerModel` | the people in the room |
| `Voice` | the call: who is in it, muting, lowering the film |
| `RemoteFile.h` | how mpv reads the host's film |

`ChatText` is the only place that makes markup out of text from other people. Everything else shows plain
text.

## `src/voice/` — sound of a call

No Qt and no network. Sound is handled in blocks of 20 ms at 48 kHz, one channel.

| File | |
|---|---|
| `voice_engine.*` | `VoiceEngine`: brings the parts together. One worker thread does all processing |
| `voice_io.*` | sound devices through miniaudio, replaceable in tests |
| `sample_ring.h` | hands samples between a device's thread and the worker without a lock |
| `mic_chain.*` | echo off, noise off, "is somebody speaking?", level, Opus |
| `echo_reference.*` | matches what the speakers play, film included, with what the microphone hears |
| `jitter_buffer.*` | one friend's voice: puts packets in order and hides lost ones |
| `voice_mixer.h` | adds the voices up |

**Between 2.x peers** voice is Opus in binary frames, for everybody in the room. **With a 1.x peer** it is
the old uncompressed form, `relay_voice_frame`, and only when exactly two people are in the room; the
old `relay_voice` module is gone. The film is lowered to 35 % while a friend talks, if the user wants that.

## `src/player/` — the film

Described in [02-media-render-pipeline.md](02-media-render-pipeline.md).

| File | |
|---|---|
| `MpvPlayer.*`, `PlayerPrivate.h` | `Player` in QML |
| `PlayerStreams.cpp` | broken streams, yt-dlp |
| `PlayerQuality.cpp` | scaling quality, colour of the film, playback details |
| `PlayerSettings.cpp` | from settings to mpv options |
| `PlayerTracks.cpp` | subtitles, sound tracks, chapters, repeat, shape of the picture, screenshots |
| `PlayerUtil.*` | small rules without mpv or a window, easy to test |
| `FilmDelays.*` | sound and subtitle delays of single films |
| `VideoItem.*`, `FilmNode.h`, `VideoSurface.*` | drawing |
| `SeekPreview.*` | pictures on the timeline |
| `RemoteStream.*` | the host's film as a source for mpv |

## `src/library/`

- `Library`, `LibraryStore`: "Keep watching". Up to 60 films with position, picture and the people you
  watched with.
- `SubtitleSearch`, `SubtitleRules`: search and download from OpenSubtitles.

## `src/platform/` — Windows

| File | |
|---|---|
| `NativeWindow.*`, `WindowMath.*` | a real Windows window without a visible frame: moving, snapping, full screen, remembering its place |
| `SingleInstance.*` | a second start hands its files and links to the running app |
| `Taskbar.*`, `MediaControls.*` | progress and buttons on the taskbar; media keys and the Windows media panel |
| `ShellTools.*` | the "Open with" list, `syncplay://`, showing files in Explorer, the message sound |
| `FileDialogs.*` | the Windows dialogs, on a thread of their own |
| `Http.*` | small web requests (WinHTTP) |
| `Updater.*` | asks GitHub for a new version, checks the SHA-256 of the download, starts the installer |
| `Links.*` | reads links and file names that come from outside |
| `Secrets.*` | text only this Windows user can read back (DPAPI) |
| `CrashDump.*` | crash files |

## `src/app/` and `src/ui/`

- `main.cpp`: start and end, see [01](01-architecture-overview.md#start-and-end).
- `App`: services for QML, such as dialogs, links, toasts, updates and full screen.
- `Settings.h`: every setting once, in one list with type, name and default. Saved 1 s after a change.
- `Backdrop`: the blurred picture behind glass. `Fonts`: loads the fonts of a theme when they are needed.

## `qml/` — the interface

| Folder | |
|---|---|
| `Main.qml` | the window and how the parts share it |
| `theme/Theme.qml` | all colours, fonts and sizes of the six themes |
| `controls/` | our own buttons, fields, sliders, menus and sheets, drawn on Qt's "Basic" style |
| `screens/` | everything else: `Home`, `ControlBar`, `SeekBar`, `RoomSheet`, `ChatPanel`, `FloatingChat`, `SettingsSheet` with its pages `Set*.qml`, `Dialogs` ... |
| `shaders/`, `fonts/`, `art/` | glass and frame shaders; fonts of the themes; pictures |

The chat has three places (`chatMode`): `side` (`ChatPanel`, the film makes room), `float` (`FloatingChat` shows new
messages, and `ControlBar` has a line to write on) and `hidden`. With `float`
the control bar folds up to that line instead of leaving (`folded`), and `Main.qml` decides when it opens again (`wanted`,
`ask()`): the pointer at the bottom edge or on the arrow, or a click on the film. `Composer` is the message box of both, and
`Main.qml` keeps the unsent text, so it moves along.

`Keys_.qml` holds all shortcuts except hold-to-talk. The list a user sees with F1 is written separately in
`Dialogs.qml`, so change both.

## `tests/`

| Test | Checks |
|---|---|
| `session_tests` | room, protocol, sync, files, old and new peers, over loopback. Each case runs in its own process; a case name as argument runs only that one |
| `links_tests` | encryption, meeting servers, WebRTC, against local stand-ins |
| `voice_tests`, `voice_qt_tests` | sound processing with pretend devices; the call in the app |
| `session_qt` | the models of `src/session` |
| `player_tests` | the player with real films, and the drawing |
| `services_tests`, `services_window_tests` | settings, library, updates, links; the window, on a desktop nobody sees |
| `player_bench` | measures drawing. Not part of `ctest` |
| `ui_demo/` | the interface with made-up content |

## `packaging/`

- `build_installer.ps1`: builds, collects, checks and packs. Takes the places of Qt, mpv and vcpkg from
  the build folder.
- `SyncPlay.iss`: the installer. It has the same id as 1.x, so it replaces it.
- `licenses/`: `THIRD-PARTY.txt` and the licence texts that are shipped.
