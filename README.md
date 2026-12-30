# SyncPlay

SyncPlay is a video player for Windows that keeps a film in step for a group of friends. One
person opens a room and shares a short code. Everyone who joins sees the same moment of the film,
and can write, react and talk while it plays. It is also a normal player for your own files and
for links.

There is no SyncPlay server and no account. The room runs inside the app of the person who opens it.

Version 2.0 is a complete rewrite. It installs over 1.x, and the first time it starts it takes over
your name, volume, subtitle look, recent films and a few other settings.

The code of the old version is kept in the branch
[`syncplay-1.x`](https://github.com/AMIRSRAD/SyncPlay/tree/syncplay-1.x).

## Pictures

![The start page with the films you have begun](docs/images/home.png)
![A film with the controls](docs/images/player.png)
![The small message bar that stays when the controls go](docs/images/chat.png)
![A room with the chat beside the film](docs/images/room.png)
![The six themes](docs/images/themes.png)

## Features

**Playing**

- Video and music files (MKV, MP4, MOV, AVI, WebM and more), decoded on the graphics card.
- Links: direct video links, HLS and DASH streams, and pages such as YouTube through
  [yt-dlp](https://github.com/yt-dlp/yt-dlp), which comes with the installer.
- A stream that drops is opened again at the same place.
- Files, whole folders, subtitles and links can be dropped on the window.
- Films continue where you stopped. The start page shows what you have begun, and with whom.
- Small pictures above the timeline, chapters, an "Up next" list, repeat, the next episode in the folder.
- Subtitles with your own look and timing, and a search on OpenSubtitles with your own free key.
- Picture sliders, HDR tone mapping, `.glsl` shaders, volume up to 130 %, evening out loud and quiet.
- Speed, picture shape, "Up next", stop, previous and next, 10 seconds back and forward, subtitles, sound track and
  volume are all on the control bar. In a small window some of them move into the menu behind "More".
- Media keys, the Windows media panel and buttons on the taskbar.

**Together**

- Play, pause, jumps and speed reach everyone. Small differences are closed by playing slightly
  faster or slower instead of jumping.
- A friend who does not have the film can watch yours. It is sent from your computer.
- Chat with replies, reactions, pictures, files, and times such as 58:12 that jump to that place.
- Emoji that float over everybody's film.
- A voice call for the whole room, with echo and noise removal. The film gets quieter while someone
  talks.
- "I'm ready", a 3-2-1 start at the same moment, and a switch to wait while somebody's film loads.

**Looks**

- Six themes: Dark glass, Daylight, Blackout, Theatre, Pop and Hi-fi. The accent colour can follow
  the film, and everything can be made larger or smaller.
- Chat beside the film, which makes room for it in full screen too. Or small: new messages show for a
  moment, and a small bar to write and react stays when the controls go. To get the controls, move the
  mouse to the bottom edge, rest on the arrow, or click the film. Or hidden.

## Watching together

**Open a room.** Press **Watch together**, type the name your friends will see and press **Open a
room**. You get a code such as `K7M2-QX4P`. **Copy invite** copies a link with the code in it. Send
your friends either one. With **Keep this code** your next rooms have the same code, so regular friends
only need it once.

**Join a room.** Click the invite link, or press **Join with a code** on the start page and enter the
code, the room's password or the link. A link never joins by itself: SyncPlay asks first. Rooms on
your own network are listed there too. **Ask to join** sends a question to the host, who lets you
in or not.

**The film.** The host opens it. A guest can then

- open their own copy. SyncPlay compares the two files and says when they differ;
- press **Watch theirs** and get the film from the host's computer. The host needs enough upload
  speed for everybody who does this;
- for a web video, agree to open the same link. Everyone then loads it from the site.

**Who controls it.** At first everybody may pause, jump and change the speed. The host can switch
that off, remove people, and turn on **Wait for everyone**.

If a connection breaks, SyncPlay joins again by itself. If the host's app was closed without closing
the room, it offers for 10 minutes to open it again with the same code. A room holds the host and up
to 64 guests.

### SyncPlay 1.3.x and Android

| | Works with 1.3.x and the Android app | Needs 2.0 on both sides |
|---|---|---|
| Joining | with an address: on the same network, or through a port opened on the router | with only the code over the internet; rooms found on the network |
| Film | play, pause, jump, speed; the same web link for all | exact timing, countdown, waiting for everyone, watching the host's file |
| Chat | text, floating emoji, files | replies, reactions to messages, seeing who is typing |
| Voice | only with 1.3.x, and when exactly two people are in the room | for everybody in the room |
| Encryption | none | always |

- **You open the room with 2.0:** press **Link for Android or SyncPlay 1** in the room and send that
  link. SyncPlay tells you when it only works on your own network.
- **They open the room with 1.3.x:** ask for their invite link. Their 6-character code alone is not
  enough.

## Internet and privacy

**How two computers find each other.** A code contains no address, so both apps meet at public
servers that anyone may use. Other people run them, not SyncPlay.

| Used for | Server |
|---|---|
| Meeting (WebTorrent trackers) | `tracker.openwebtorrent.com`, `tracker.webtorrent.dev` |
| Meeting (MQTT broker) | `test.mosquitto.org` |
| Learning your own internet address (STUN) | `stun.cloudflare.com`, `stun.l.google.com` |

All three meeting servers are used at once, so one of them may be down. The host stays connected to
them while the room is open to other networks. A guest who came in this way stays connected until
they leave.

**What the servers can see.** The IP addresses of the computers that connect, a random-looking name
for the meeting place, and short encrypted notes. They do not see the code, your names, the film or
the chat. The notes hold the addresses of the two computers and can only be read with the code.
Guessing a code that SyncPlay made is not practical. A password of your own could be guessed, so it works
only on your own network, never through these servers.

**The connection itself is direct**, from computer to computer, and encrypted. Film, chat and voice
never pass through the meeting servers or any other server in between. Direct also means that the
host and each guest can learn each other's IP address. On your own network 2.0 encrypts as well.
Anyone who has the code can come in, so share it only with people you trust. **New code** in the room
makes the old one useless.

**The link for Android or SyncPlay 1** needs your internet address. If the router does not tell it, SyncPlay asks
a web service (ipify.org or icanhazip.com), only when you press that button.

**Your router.** SyncPlay also asks the router (by UPnP) to open one port, normally 49152. It does so
without asking you, every time you open a room, unless you have switched rooms over the internet off (see
below). This is a second way in, and for 1.3.x and Android the only one from outside; what those apps
send is not encrypted. While the port is open, anyone on the internet can reach SyncPlay on your computer
through it. They need the code to come in. Only people on your own network can ask to join without it. SyncPlay closes the port with the room. If the app or the computer stops suddenly, the port
can stay open for up to an hour, on some routers until you remove it in the router's settings.

**Switching it off.** Turn off **Friends on other networks**, in the room or in *Settings, Watching
together*. Then no meeting server is contacted and no port is opened. People on your own network can
still join. **Show my room on this network** in the same settings hides the room from the list on
other computers.

**When it does not work.** Some routers and mobile networks do not allow a direct connection, and
there is no server that could stand in. SyncPlay then says that the two networks do not let you
connect directly. Try this:

1. Send the link from **Copy invite** instead of only the code. If the router has opened its port,
   the link also holds that address.
2. Turn off a commercial VPN on the host's computer. It usually hides the router.
3. Forward TCP port 49152 to the host's computer in the router's settings. The guest then joins with
   the host's internet address and the code, for example `203.0.113.5:49152 K7M2-QX4P`.
4. Use the same Wi-Fi, or a VPN that puts both computers into one network. With such a VPN the guest
   joins with the host's address in it and the code, written as in step 3.

If people on your own network cannot join either, allow SyncPlay in the Windows firewall. The port can
be changed in *Settings, Watching together*. If it is taken, SyncPlay uses another one and puts the
right one into the invite.

**What else goes online.**

- SyncPlay asks GitHub at each start whether there is a new version. Switch it off with *Settings,
  App, Look for updates*.
- A subtitle search sends the film's name and a fingerprint of the file to OpenSubtitles.
- Links are loaded from their own sites.

*Settings, Playback, Use Windows' proxy* sends links, updates, the meeting servers and connections to
a room's internet address through your proxy. The direct connection made with the code does not use
it.

**What stays on your computer.** Chats are kept as readable text in your user folder, so that they are
there next time. Switch this off with *Settings, Look, Keep messages*, or delete them in *Settings, App*.
The room password and the OpenSubtitles key are stored encrypted by Windows.

## Download

Get the installer from **[Releases](https://github.com/AMIRSRAD/SyncPlay/releases)**. It needs 64-bit
Windows 10 (version 1809) or later.

SyncPlay opens `syncplay://` invite links and appears in the "Open with" list for video files. Your
default player stays as it is. When there is a new version the app says so, and installs it when you
agree.

## Keys

`F1` shows the keys in the app.

| Key | |
|---|---|
| `Space`, `K` | Play or pause |
| `←` `→` | Back or forward 5 seconds (can be changed) |
| `Ctrl` + `←` `→` | 10 seconds |
| `Shift` + `←` `→` | 1 minute |
| `0` to `9`, `Home` | Jump to a tenth of the film, to the start |
| `,` `.` | One picture back or forward |
| `[` `]`, `Backspace` | Slower or faster, normal speed |
| `↑` `↓`, `M` | Volume, sound off |
| `N` `P`, `L` | Next or previous film, "Up next" list |
| `S`, `D` | Next subtitle, next sound track |
| `A` | Repeat a part of the film |
| `Ctrl+S` | Save this picture (in Pictures\SyncPlay) |
| `I` | Playback details |
| `F`, `F11`, `Esc` | Full screen, leave it |
| `R` | Open a room, or show it |
| `Enter`, `T` | Write a message |
| `C` | Chat beside the film, small, or hidden |
| `V`, `B` | Mute yourself in a call, hold to talk (when switched on) |
| `Ctrl+O`, `Ctrl+U`, `Ctrl+V` | Open a file, open a link, play a copied link |
| `Ctrl+,` | Settings |

Mouse on the film: one click shows the controls and never pauses, double-click for full screen, wheel for volume, right-click for
the menu.

## Build from source

You need Windows, Visual Studio with C++, CMake 3.25 or later, Ninja, vcpkg, Qt 6.11 for MSVC
(including Qt Shader Tools and Qt Image Formats) and a libmpv SDK. vcpkg installs the libraries named
in `vcpkg.json`. Qt and libmpv are not among them.

**libmpv.** SyncPlay draws through mpv's Direct3D 11 render API, so the SDK must contain
`mpv/render_d3d11.h`. Use a build without GPL parts, such as the `mpv-dev-lgpl-x86_64` packages of
[mpv-winbuild](https://github.com/zhongfly/mpv-winbuild), arranged like this:

```text
<mpv>/include/mpv/client.h
<mpv>/lib/mpv.lib
<mpv>/bin/libmpv-2.dll
```

If there is no `mpv.lib`, make one from the names the DLL exports:
`lib /def:mpv.def /machine:x64 /out:mpv.lib`. The `.def` file must start with `LIBRARY libmpv-2.dll`,
or the app will look for a DLL that does not exist.

Open the "x64 Native Tools Command Prompt" of Visual Studio, start `powershell` in it, and use your
own paths:

```powershell
cmake -S . -B build/release -G Ninja `
  -DCMAKE_BUILD_TYPE=RelWithDebInfo `
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake `
  -DVCPKG_TARGET_TRIPLET=x64-windows `
  -DCMAKE_PREFIX_PATH=C:/Qt/6.11.3/msvc2022_64 `
  -DMPV_ROOT=C:/packages/mpv

cmake --build build/release --target SyncPlay
```

The result is `build/release/SyncPlay.exe`. To start it from there, Qt's `bin` folder must be on
`PATH`. For YouTube and similar pages put `yt-dlp.exe` beside it, on `PATH`, or in
`%APPDATA%\SyncPlay2\tools`.

`CMakePresets.json` contains the author's own paths. Change them before you use it.

### Tests

Add `-DSYNCPLAY_BUILD_TESTS=ON`, build everything and run `ctest` in the build folder, with the `bin`
folders of Qt, libmpv and vcpkg on `PATH`. The tests use no router and no public server, make no sound
and do not touch your settings. The player and services tests need sample films from a folder that is
not in the repository. Its path is set in `tests/player/CMakeLists.txt` and
`tests/services/CMakeLists.txt`.

### Packaging

```powershell
packaging\build_installer.ps1 -BuildDir build\release
```

Run it in the same window, with [Inno Setup 6](https://jrsoftware.org/isinfo.php) installed. It
builds the app, collects the files it needs, adds yt-dlp and the licences, starts the result out of
sight as a check, and writes `packaging\dist\SyncPlay-Setup-<version>.exe`. The version number comes
from `CMakeLists.txt`.

## Diagnostics

- *Settings, App, Write a log* writes `%APPDATA%\SyncPlay2\syncplay.log`. It is off by default.
- A crash leaves a `crash-*.dmp` file in the same folder. The newest five are kept.
- *Settings, App, Log and crash files* opens that folder.
- `I` shows how the film is being played: format, decoder, lost pictures and more.

## Limits

- Windows only.
- Rooms over the internet depend on free public servers and on both routers. Nothing stands in when
  they fail.
- The room ends when the host closes it.
- The connection to a guest with 1.3.x or Android is not encrypted.
- Files sent in the chat can have up to 2 GB.
- Video pages work as long as yt-dlp knows them. When one stops working, put a newer `yt-dlp.exe`
  into `%APPDATA%\SyncPlay2\tools`.

## Layout

```text
qml/           the interface: screens, controls, themes, shaders, fonts
src/app/       start-up, settings, the object the interface talks to
src/player/    mpv, drawing the film, streams, timeline pictures
src/session/   room, chat, people and voice, as the interface sees them
src/voice/     the sound of a call
src/library/   "Keep watching" and the subtitle search
src/platform/  Windows: window, taskbar, media keys, updates, crash files
src/ui/        blurred background, fonts
sync/          keeping films in step, the session
network/       room server and client, encryption, finding each other
core/          small helpers without Qt
tests/         tests, and a demo of the interface with made-up content
packaging/     installer and licences of the parts used
docs/          how it works inside
```

The technical documentation starts at [`docs/README.md`](docs/README.md).

## License

Proprietary — see [`LICENSE`](LICENSE). Copyright © 2026 Amirsalar Saberi rad. All
rights reserved. Bundled third-party components retain their own licenses.
