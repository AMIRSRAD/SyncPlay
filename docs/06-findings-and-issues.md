# 06 — Findings & Issues

What a developer should know that the code does not show at once: security rules that must stay, traps
that cost time before, limits we accept, and what is unfinished. Fixed bugs of 1.x are left out unless they
teach something; the git history has them.

---

## Security rules

Everything that comes from another person is untrusted, also from the host.

### 1. File names from other people

A shared file arrives with a name chosen by the sender. In C++ `folder / name` becomes `name` alone when
it is an absolute path, and `..` leaves the folder. 1.x once wrote wherever the sender wanted.
`sanitizeShareFileName` reduces the name to a bare file name, and `resolveSharePath` never overwrites a
file. Every new way to receive a file must use both. A path that a peer sends is never opened or shown in
Explorer.

### 2. Files need a yes

Files wait under a random name in `%TEMP%\SyncPlay-incoming` until the user accepts and the checksum is
right. Pictures in the chat are the exception, if "Show pictures people send" is on: up to 8 MB, only
PNG, JPEG, WebP and GIF recognised by content, and still pictures are written again as our own file before
they are shown.

### 3. Invite links need a yes

A `syncplay://` link can come from any web page, and whoever runs the room controls the film. A clicked
link only opens the question "Join this room?".

### 4. Text from other people

`ChatText` is the only place that turns text into markup. Names, titles and messages are shown as plain
text everywhere else.

### 5. The host decides

A guest can ask to pause or jump, never send `state`. Joining as host needs `hostKey`, a secret that never
leaves the host's process. The host's film server gives out only the file being played, never a path from
the request.

### 6. What the code protects, and what not

- Ten wrong codes from one address block it for 5 minutes, even for the right code.
- Watching or probing an encrypted connection between 2.x apps does not help in guessing the code (CPace).
- **The meeting servers are different.** Topic and key come from the code alone, so whoever watches a
  server can try codes at home without asking anybody. scrypt makes each try slow, and a generated code has
  2^40 possibilities. A password that people choose is not safe there, so it is never used for the internet
  road. "Keep this code" gives friends the same comfort with a code that cannot be guessed.
- **Removing somebody makes a new code** and ends the password for that room, because an app that starts again
  gets a new id. The others are told the new code.
- A typed address with an 8-character code still falls back to a plain connection when the host does not answer
  `hello`, because hosts of 1.x can have such a password. Links with `v=2` never fall back.
- 1.x connections are not encrypted. Everybody on the way can read chat, voice and files.
- On a direct connection the host and each guest see each other's IP address.
- **A room is open to the whole internet by default.** With "Friends on other networks" on, the router is
  asked for a port as soon as the room opens. What can be reached then, and what may stay behind after a
  crash, is in [05](05-signaling-protocol.md#the-router-port). Whatever the server answers before `join` is
  answered to strangers too.

### 7. What is stored

The room password, the OpenSubtitles key and the open room (`room.dat`) are encrypted for the Windows user.
Chats are not: the files are readable text, and only the room's code is hidden from the file name.

---

## Traps

### Network

- **The preferred network adapter does not limit the server.** It changes the address in invites. The
  server always listens on all adapters (`0.0.0.0`).
- **Port 49152 is in the range Windows gives out freely.** Hyper-V and WSL can reserve blocks of it, so
  28252 to 28254 and then any free port follow. LAN discovery has a second port for the same reason.
- **The WebSocket library sets `SO_REUSEADDR`**, which on Windows lets two programs share a port. The
  server therefore tests the port first.
- **`send()` of libdatachannel throws** when the other side has just gone, even right after `isOpen()`.
  This once ended the host's app. All sending goes through `Link`, which catches it.
- **libdatachannel does not check certificates for `wss://` on Windows.** The meeting servers are reached
  through WinHTTP instead (`wss_client`).
- **UPnP must search on the right adapter.** A VPN or a virtual adapter otherwise swallows the question.
- **Mesh VPN addresses (100.64.0.0/10) do not count as private.** They are not put into invites, so guests
  type `address:port CODE`.

### Sync

- **A jump is announced when it lands**, not when it is asked for. mpv returns the old position until then,
  and a paused guest would stay at the old place.
- **No `state` while a stream is loading again.** The player reports position 0 then.
- **A guest that is loading must not jump.** That empties its buffer and it loads again.
- **The paused state is repeated every 5 s.** A pause that was sent once and got lost left a guest playing.
- **mpv's position moves in steps of a frame** (42 ms at 24 pictures a second). Compare smoothed positions
  only, or the correction never rests.

### Player

- **libmpv has `ytdl` off by default**, unlike the mpv program.
- **The yt-dlp hook remembers a failed search** until its option changes (`lookForYtDlp`).
- **An import library made from the DLL must name `libmpv-2.dll`**, or the app looks for `mpv.dll`.
- **libmpv-2.dll cannot load without a `vulkan-1.dll`**, which only graphics drivers bring. Ours
  (`src/platform/vulkan`) says that there is no Vulkan; the app draws with Direct3D 11. If a newer libmpv asks for
  more functions, add them there: `dumpbin /imports:vulkan-1.dll libmpv-2.dll`.
- **mpv must end before Qt's renderer does**, and its device state must be cleared around every call.
- **A new size of the film can cost half a second.** Never animate the size mpv draws at; see
  [02, Drawing a frame](02-media-render-pipeline.md#drawing-a-frame).
- **Test with real films.** The made-up test films compile far fewer shaders and hid that problem.
- **Answers from mpv come late** and may belong to the film before. Compare `filmNo` before using one.

### QML

- **`Array.from(text)` cuts emoji in halves**, and they show as question marks. Walk through the text by hand, as
  `EmojiPicker.qml` does.

### Windows

- **Paths go through `core/utf.h`.** A `std::string` path uses the Windows code page and breaks on other
  names.
- **Nothing slow on the GUI thread.** A film on a network drive that is gone takes seconds to answer "does
  it exist?".
- **The window is shown after its first frame**, or Windows paints it white while the app starts.

---

## Limits we accept

- **No relay server.** Two routers that both refuse direct connections cannot be joined by a code alone. A
  relay would cost money and see all the traffic.
- **Free meeting servers.** They are run by others without any promise. Three are used at once; the list is
  in `rendezvous.cpp`, with the reasons why others were left out. Apps with different lists still meet if
  one server is common.
- **After "New code" or a removal, 1.x guests stay in the room** but cannot come back by themselves after a lost
  connection: they do not know the message that brings the new code.
- **The host's upload** is shared by all guests who watch the host's film.
- **The room lives in the host's app.** Nobody else can take it over.
- **1.x guests** correct their film with the old method, so they are less exact than 2.x guests.

---

## Unfinished or inconsistent

State of 2.0.0.

- **The release workflow** (`.github/workflows/release.yml`) has never run to its end on GitHub: the installer of 2.0.0 was
  built on the development PC. The libmpv
  build it needs disappears from its site after 30 days, so it is first looked for in a release `build-files`
  of our own repository.
- **Memory reserved by the graphics driver** climbs to 1.1 to 1.3 GB while films play, then stops. Real use stays near
  350 MB. The cause is not known.
- **Never tried, because it needs other hardware or people:** two homes with real routers, two PCs finding each
  other on a network, IPv6, the sound of a call on real microphones, an HDR screen, losing the graphics device.

### No button yet

The settings `subMarginX`, `subMarginY` and `subAlignY` work in C++ but nothing in QML uses them.

### Old documents

`SyncPlayDoc.txt` is the design of the first version and describes neither 1.x nor 2.0.
`docs/v2/feature-inventory.md` lists what 1.3.2 had; many files it names are gone.
