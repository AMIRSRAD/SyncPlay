# 05 — Signaling / Relay Protocol

Everything up to "Security model" is what 1.3.2 speaks, and 2.x still speaks all of it unchanged.
What 2.0 adds is in [2.0 additions](#20-additions); what a port needs of that is in
[For other implementations (Android)](#for-other-implementations-android).

## Transport

- 1.x: **WebSocket only**, over plain `ws://` (no `wss://`/TLS). Implemented with
  libdatachannel's `rtc::WebSocket` (client) and `rtc::WebSocketServer` (host).
  2.x peers may also meet over a WebRTC data channel, and encrypt either.
- Every message is a **JSON text frame** with a `"type"` field. Relayed messages also
  carry `"code"` (the server stamps/overwrites it). `ping`, `peer_update`, `join_error`
  and `share_flow` have no `code`; `pong` echoes the `ping`. Binary payloads
  (voice PCM, file chunks) are **base64-encoded inside the JSON**.
- Default port **49152**. The server always binds `0.0.0.0` (the "preferred
  interface" setting only affects the advertised URL, not the bind — see
  [06-findings-and-issues.md](06-findings-and-issues.md)).

## Roles & sessions

- A `Session` is a room keyed by one or more **codes** (aliases share one Session),
  holding one **host** socket and N **guest** sockets. `mode` in `join` is always `"relay"` and
  is not looked at any more.
- **Codes** are 8 (up to 1.3.2: 6) uppercase chars from `ABCDEFGHJKLMNPQRSTUVWXYZ23456789` (omits
  `0/O/1/I`), generated from `std::random_device` in `generateCode()`.
- A guest joins by sending `join` with the code. Codes the server did not create are
  refused with `join_error` / `unknown_code`; the client leaves and tells the user.
- Codes and session passwords **ignore letter case** on the server (1.3.1), because join
  boxes only type capitals. Clients still send what the user typed: older hosts compare
  exactly. The relayed `code` is the server's lowercase key; do not compare against it.
- Joining as `role:"host"` also needs the session's `hostKey`, a random secret the
  server hands only to the host client in its own process. Knowing the code is not
  enough to take over. When the real host reconnects, its previous socket is closed.
- A session outlives its peers until the server stops, so a host whose own link blips
  can always rejoin.

## Message types

| `type` | Direction | Fields (besides `type`,`code`) | Meaning |
|---|---|---|---|
| `join` | client → server | `role`, `mode`, `name`, `hostKey` | Join/identify on a session (`name` = display nickname; `hostKey` only for `role:"host"`) |
| `join_error` | server → client | `reason` | Join refused: `unknown_code`, `not_host` or `too_many_attempts` |
| `state` | host → guests | `timestamp`, `playing`, `speed`, `seq`, `lat` | Authoritative playback state (+ host one-way latency) |
| `file` | host → guests | `size`, `duration`, `hash` | Source identity for verification (local hash or `url:<link>`) |
| `open_url` | host → guests | `url`, `repeat?` | Host is sharing a network stream URL (guest consent-prompts). `repeat: true` = sent again because somebody joined |
| `chat` | any → others | `text`, `sender`, `id` | Chat message |
| `reaction` | any → others | `emoji` | Ephemeral floating emoji reaction (≤ 16 bytes) |
| `buffering` | any → others | `sender`, `active` | Peer's stream cache ran dry / recovered (never queued offline) |
| `intent` | guest → host | `action`, `value` | Control request (play/pause/seek/seek_delta/speed) |
| `ping` | client → server | `t` | RTT probe (echoed back) |
| `pong` | server → client | `t` | Echo of `ping` (RTT = now − t) |
| `share_meta` | sender → others | `id`, `name`, `size`, `totalChunks`, `sender` | Start of a file transfer |
| `share_chunk` | sender → others | `id`, `index`, `data` (base64) | One file chunk |
| `share_done` | sender → others | `id`, `sha1?` | End of transfer (+ optional checksum) |
| `share_flow` | server → sending guest | `paused` (bool) | Hold / resume `share_chunk`s while slower peers catch up |
| `relay_voice_start` | peer → peer | — | Begin voice |
| `relay_voice_stop` | peer → peer | — | End voice |
| `relay_voice_frame` | peer → peer | `data` (base64 PCM) | One audio frame |
| `peer_update` | server → clients | `host` (bool), `guests` (int), `names` (array), `hostName` | Presence update + roster |

> The internal field is `timestamp` on the wire; conceptually it is the playback
> position in seconds (see `SyncState.time` in [04-sync-algorithm.md](04-sync-algorithm.md)).

### Chat identity

`chat` carries the author out-of-band: `sender` (nickname) and `id` (a stable
per-message key). Earlier builds glued the author into the text as `"nick: msg"`,
which mis-attributed messages once more than one guest was connected and broke on
nicknames containing `": "`. Messages from those older peers arrive with empty
`sender`/`id`, and the receiver falls back to parsing the `"nick: msg"` prefix, so
mixed-version sessions still work. `id` also keys replies, reactions and "seen" in 2.x.

### Peer roster

`join` carries the sender's nickname as `name`; the server keeps it per socket and
echoes the whole roster on every `peer_update`: `names` is the guest list (index-aligned
with `guests`) and `hostName` is the host. Entries are empty strings for peers whose
client predates the field — render those as "Guest".

Two details a port must get right:

- **`names` contains you.** The server sends the same guest list to everyone, so a guest
  must drop exactly one entry matching its own nickname before diffing — dropping every
  match would hide a peer who happens to share your name.
- **Renames re-send `join`.** Changing the nickname mid-session re-announces on the same
  socket; the server updates the existing peer rather than adding a new one.

Clients diff successive rosters to announce joins and departures by name. A departure is
only visible through that diff — there is no explicit leave message.

### Repeated stream offers

The host sends its link to everyone whenever the guest count grows, since `open_url` cannot
target one guest. Those copies carry `repeat: true`; a guest ignores one whose `url` equals
the last it was offered in this session. Without the flag (a new choice by the host, or an
older host) it always prompts.

## Server authorization rules

`SignalingServer::onLinkText` parses each message on the network thread and answers pings there;
`handleMessage` applies these rules on the owning thread.

- Only **guests** may send `intent`.
- Only the **host** may send `state`, `file` and `open_url`.
- Malformed messages (bad JSON, wrong field types) are dropped, never fatal.
- `ping` is echoed as `pong` to the sender (works pre-join, so latency is known
  before the first `state`).
- `relay_voice_*` requires **≤ 1 guest** (point-to-point voice) and routes
  host ↔ the single guest.
- Fan-out: `state`/`file`/`open_url` host → all guests; `chat`/`reaction`/`share_*`
  host → all guests and guest → host + other guests.

## App-wide proxy

When the "Use Windows' proxy" setting is on, the app reads the Windows proxy
(`net_proxy`) and applies it to the signaling WebSocket (`SignalingClient::setProxy`,
**local addresses exempt** so self-hosting works), the meeting servers, mpv's `http-proxy`
for stream playback, and web requests (updates, OpenSubtitles). Off by default — all
connections are then direct.

## Invite links

`syncplay://join?code=<code>&url=<ws-url>` deep links (produced by "Copy
invite", registered per-user at startup and by the installer; 2.x adds fields, see
[Invite links in 2.0](#invite-links-in-20)). See
[03-subsystem-map.md](03-subsystem-map.md).

**The `url` is untrusted.** A link can come from any web page, chat message or QR
code, and joining makes that relay authoritative over local playback (it drives
play/pause/seek/speed, injects chat, and can raise the `open_url` prompt).
`Links::parseInvite` (links opened from outside) and `SyncSession::parseJoinText` (what is
pasted or typed) therefore reject any `url` that is not `ws`/`wss`/`http`/`https`
or exceeds 2048 bytes, and **neither entry path joins on its own** — both the
cold-start and the already-running (`WM_COPYDATA`) paths stage the invite behind a
consent dialog naming the host and code, which additionally warns when accepting
would disconnect an active session. A reimplementation should gate invites the same
way; the browser's own "open this app?" prompt names the application, not the relay.

### Which address a link carries

`url` is deliberately a **private LAN address** (`serverUrl()`): right for the common case, useless off
the network, and usually the only one that works inside it. The public address is there only while the
router forwards a port to this PC: as `alt` in the invite, and as `url` in the separate "Link for Android
or SyncPlay 1". That one has the LAN address otherwise. The outside port can differ from the local one.

### The router port

**It is opened by default.** As soon as a room opens, 2.x asks the router by UPnP
(`core/port_mapping.cpp`) to forward a TCP port to this PC. There is no click and no question. The only
condition is "Friends on other networks" (`internetRooms`), which is on unless somebody turned it off.
1.3.2 did this only when the host clicked "Copy internet link".

- **Which port.** The room's own, normally 49152. If another device already has it on the router, one of
  the next four. The rule accepts every address on the internet.
- **For how long.** The rule is leased for 1 h and renewed every 20 min. Many routers accept only
  permanent rules; they get one. It is removed when the room closes or the switch is turned off. After a
  crash or a power cut nobody removes it: a leased rule ends within the hour, **a permanent one stays in the
  router** until it is deleted there or a later room uses and closes the same port. When the app is closed
  with an open room, it waits up to 1.5 s for the router. If a renewal fails, it is tried again every minute.
- **What this exposes.** While the room is open, the room server on this PC can be reached from the
  whole internet, and a port scan finds it. Anyone may connect (up to 256 connections, 30 s each without
  joining) and see from the answers that SyncPlay runs here. To get in they need the code or the
  password. Knocking without a code works from private and local addresses only. What 1.x and Android
  apps send over this port is **not encrypted**. Every invite contains the public address.
- **Who learns the address.** The router itself says what its public address is. A web service (ipify.org, icanhazip.com)
  is asked only when the host presses "Link for Android or SyncPlay 1" and the router gives no answer.
- **When it does not work**, the room panel says so: no UPnP (`no_upnp`), the router said no (`refused`), or
  the router has no public address itself (`cgnat`: shared by the provider, or a second router in front). A
  full-tunnel VPN on the host looks like `no_upnp`, because it captures traffic to the router too.
- **Switching it off.** Turn off "Friends on other networks", in the room or in Settings, Watching together.
  It works at once, also in an open room. The same switch turns off the meeting servers; there is none for
  the port alone. People on the same network can still join. The server goes on listening on all adapters, so a
  port that somebody forwarded by hand in the router stays reachable.

**Port fallback.** The configured port (49152) is tried first, then 28252–28254, then any
free one. Links carry the port, so guests need nothing. The server checks that the port is
free before binding, because the WebSocket library's `SO_REUSEADDR` would otherwise let two
Windows programs share it silently.

## Client robustness

- What arrives is parsed on the network thread, pushed onto a `core/TaskQueue` and processed on the
  owning thread via `pumpEvents()`, so message handling and session-map mutation are single-threaded.
  Pings, voice packets and film data are handled on the network thread, where they do not wait.
- A guest may try several addresses at once. **Every attempt has a number** that its callbacks carry; those
  of an attempt that was given up or replaced are dropped.
- Chat, control requests and file shares written while the connection is away are kept
  (`queueOrSend`/`flushPending`, at most 1000 messages or 4 MB) and sent once it has joined again.
  `state`, `buffering`, reactions and voice are not: they would be wrong by then.
- `rtc::WebSocket::send()` **throws** when the peer has just gone, even right after an
  `isOpen()` check. Every send goes through `Link` (`network/link.cpp`), which catches it; before
  1.3.1 one guest dropping at the wrong moment could end the host's app.
- A guest that never got in leaves the session with a message ("Could not reach the
  host…"). Once it has joined, drops are retried with backoff instead.
- `SignalingClient::dispatch` sorts messages by `"type"` and base64-decodes voice/share payloads. Bad JSON
  is ignored (`nlohmann::json::parse(..., false)`).

## Voice frames

Raw **s16 / 48 kHz / mono PCM**, base64-encoded into `relay_voice_frame` — **not**
Opus or any codec, and **not** SRTP. This is bandwidth-heavy (~768 kbps before
base64's ~33% inflation). A frame may have any size. 2.x cuts what it receives into blocks of 20 ms and
plays them through the same `JitterBuffer` as Opus voice (`src/voice`), 40 to 100 ms behind; what piles up
after a network hiccup is skipped, so the call does not stay behind.

## File share

`share_meta` → N × `share_chunk` → `share_done`. The receiver enforces:
in-order chunks (`index == expectedChunk`), `receivedChunks < totalChunks`,
`received + size <= declared size`, and the 2 GB cap. SHA-1 integrity is checked
when `share_done` carries a `sha1` (optional — treated as OK when empty). The output
path is chosen by `resolveSharePath` (Downloads + de-dup).

> The remote-supplied name is sanitized by `sanitizeShareFileName` (reduced to a bare
> filename; separators, drive letters and `..` stripped) before `resolveSharePath`
> joins it to Downloads. Any port of this protocol must do the same — an unsanitized
> name is an arbitrary-file-write hole. See [06-findings-and-issues.md](06-findings-and-issues.md) item 1.

**Consent.** The receiver writes into `%TEMP%/SyncPlay-incoming` under a random name.
Only when the user accepts the prompt *and* the checksum matches is the file moved to
Downloads; declining deletes it. The sender needs no change, so this works with any peer.

**Pacing.** Chunks are 32 KB. The sender waits while its socket has more than 64 KB
unsent, and the server keeps a separate queue per peer for `share_*`, so `state` and
chat go ahead of file data. A transfer with no data for 90 s is dropped.

**Flow control (1.3.1).** When a peer's queue passes 4 MB the server sends the sending guest
`share_flow` `{"paused": true}`, and `false` once every queue is under 1 MB. Senders that
ignore it still work, but a peer more than 32 MB behind, or any peer while more than 128 MB wait for all
of them, misses chunks and its transfer fails. A peer that takes nothing at all for 15 s is disconnected.
A sender that reconnects starts unpaused.

## Security model (as implemented)

- No TLS: chat, voice and shared files can be read by anyone on the network path.
- Guests need only the code (32⁶ ≈ 1.07e9) or the session password. After 10 wrong codes an
  address is refused for 5 minutes, even with the right code (`too_many_attempts`).
- Only the holder of the `hostKey` can act as host.
- The host must accept an inbound TCP port (firewall rule).
- Treat it as **trusted people only**, and use a VPN over the internet for privacy. The design doc's "encrypted channel" / "no
  metadata on server" claims do not hold for this relay path.

This section describes 1.x connections. Between 2.x peers see [Encryption](#encryption).

## 2.0 additions

All of this is optional. Unknown fields and unknown message types were always ignored, and the
server sends new types only to peers that asked for them, so 1.x peers see nothing new except a few
extra fields in messages they already know.

### Saying "I am 2.x"

`join` gains four optional fields:

| Field | Meaning |
|---|---|
| `caps` | `["v2"]`: send me the new messages |
| `pid` | who I am: 16 lowercase hex digits, the same for as long as the app runs |
| `pidKey` | proof that the `pid` is mine: 32 hex digits, `pid` = first 16 digits of `SHA-1(pidKey)`. Only sent over an encrypted connection |
| `knock` | `true`: I have no code, please ask the host |

The server gives everybody a `pid`, also 1.x peers and peers whose `pid` is taken by somebody else. A
new connection with a proven `pid` replaces that person's old one. The server **stamps `pid` on every
message it relays**; whatever the sender wrote there is overwritten. Trust it, not `sender`.

New reasons in `join_error`: `waiting` (the knock was passed on, stay connected), `declined`,
`removed` (by the host; that `pid` cannot come back, and the room gets a new code at once), `room_full` (64 guests), `closed` (the host has
closed the room for good; sent to 1.x guests too. Stop reconnecting). `removed` and `closed` can
also come in the middle of a stay, just before the connection ends. Without `closed` a guest keeps trying,
because the host may only have lost the connection or restarted. 1.3.2 stops as well, with "The host refused
the connection."

`let_in {code}` tells a guest the room's code: after an answered knock, or when the host has changed
the code. Use it for reconnecting. `leave {}` before closing means "on purpose"; without it a 2.x
guest is shown as away for 60 s.

### New fields

| Message | Fields |
|---|---|
| `peer_update` (to 2.x peers only) | `roster: [{pid, name, host, v2, away}]`, `hostPid`, `you` (your own `pid`), `guestControl` (may guests control playback) |
| `state` | `at`: the host's clock in ms when it was at `timestamp`. `act`, `by`, `byPid`, `val`: what a person did, see below |
| `pong` | `st`: the host's clock in ms |
| `file` | `name` (title of the film), `stream` (16 characters; present when guests may watch the host's file). `size: 0` means the host has closed the film; 1.x peers are not told |
| `chat` | `pid`, `film` (position in seconds), `replyTo: {id, sender, text}`, `image` (id of the shared file to show with the message). A message with an `image` and no text is not sent to 1.x peers: they get the file |
| all relayed messages | `pid` |

`act` is `play`, `pause`, `seek` (`val` = position), `speed` (`val` = speed) or `wait`. `wait` comes with
`playing: false` while the host waits for `by`, whose film is loading, for at most `val` more seconds;
`val: 0` means it has given up on them. A `state` without `act` is only a repetition.

The clock is the host's monotonic clock and means nothing by itself. How it is used is in
[04-sync-algorithm.md](04-sync-algorithm.md#between-2x-peers).

### New messages (2.x peers only)

| Type | From | Fields |
|---|---|---|
| `countdown` | host | `at` (host clock ms when playback starts; `0` = called off), `from` (position) |
| `chat_react` | anyone | `id` (of the message), `emoji`, `on` |
| `typing` | anyone | `on` |
| `seen` | anyone | `id` (last message read) |
| `presence` | anyone | `ready`, `file` (short word, e.g. `same`), `time`, `ping` (ms, -1 unknown), `call`, `muted`. On change and every 5 s |
| `call` | anyone | `on`, `muted` |

The server rebuilds these field by field: anything not in the table is dropped. The last `presence`
and `call` of everybody are repeated to newcomers.

### Binary frames (2.x peers only)

The first byte is the type; numbers are big endian.

| Type | Layout |
|---|---|
| `V` voice | `V`, pid (8 bytes, stamped by the server), sequence number (2), one Opus packet, see [Voice packets](#voice-packets). Goes to everybody in the call (`call.on`), never back, never stored. At most 1500 bytes |
| `R` read the host's film | `R`, request number (4), offset (8), length (4, at most 1 MB), `stream` id (16 characters). Length 0 withdraws everything this guest has asked for |
| `D` answer | `D`, request number (4), flags (1), offset (8), data. Flags: 1 = last piece of this request, 2 = there is no such stream |
| `F` piece of a larger message | `F`, flags (1), data. Flags: 1 = first, 2 = last, 4 = the whole is text; the upper four bits number the queue it belongs to. Pieces of different queues may be mixed, those of one queue are in order. The whole is at most 1 MB |

Voice from a 2.x peer never reaches a 1.x peer and the other way round: `relay_voice_*` still works
between exactly two people.

#### Voice packets

Opus, 48 kHz mono, exactly 20 ms in each packet; any other length is dropped. 2.x sends 28 kbit/s with
in-band FEC and discontinuous transmission.

- **The sequence number counts packets, not time.** It starts anywhere and goes up by 1 with every packet
  sent, end marks included, also across pauses and calls (it wraps after 65535). In a pause nothing is sent
  and nothing is counted. So a gap in the numbers always means loss, never silence.
- **A packet of 1 or 2 bytes ends a burst of speech.** 2.x sends one single byte, `0x48`, which is a valid
  empty Opus packet. It does so once, when Opus itself reports silence (its DTX) or when the app closes
  the microphone after a sentence or for muting. Then it is quiet until the next word.
- A receiver plays what it has up to the end mark and then falls silent. The first packet after it starts a
  new burst; how long the pause was cannot be told from the numbers.
- Without the end mark a pause looks like loss: 2.x makes up at most 100 ms of sound before it falls silent.
- A lost packet can be recovered from the FEC copy in the next one.
- A jump of more than 500 numbers is taken as a sender that has started again.

The host answers `R` only for the film it is playing now, takes turns between guests, and never keeps
more than 192 KB waiting for one of them.

**What goes first.** When a connection is slower than what we want to send, each peer has five queues:
control (`state`, `countdown`, `peer_update`, `intent`…), voice, chat, film, shared files. A lower one is
only served when the higher ones are empty, and at most 64 KB of film or file data is handed to the
socket ahead of time.

### Encryption

Over a WebSocket a 2.x guest may send `hello` as its very first message. A 2.x host answers, both prove
that they know the room's code or password, and from then on **every frame is a binary frame**. A wrong
code ends the connection and counts as a wrong guess. The key exchange is CPace on X25519
(draft-irtf-cfrg-cpace, suite CPACE-X25519-SHA512), so watching or probing a connection does not help in
guessing the code; the reasons are at the top of `network/secure_channel.cpp`.

```
guest: {"type":"hello","v":2,"sid":<16 random bytes>,"pub":<32 bytes>}
host:  {"type":"hello","v":2,"pub":[<32 bytes>, ...]}            one for each secret, at most 4
guest: {"type":"confirm","mac":[<32 bytes>, ...]}                in the same order
host:  {"type":"confirm","mac":<32 bytes>}   or   {"type":"confirm","error":"wrong_code"}
```

Bytes are base64. The host's secrets are the code, the password if there is one, and the empty string
if it takes knocks; the guest knows one of them and the reply tells which one matched.

- `pub`: the generator is CPace's for the secret, channel `SyncPlay 2 secure channel` and the guest's
  `sid`. The host uses a fresh scalar for each secret.
- Session key: CPace's ISK in the initiator-responder order. The guest's associated data is `guest v2`; the
  host's is `host v2 `, one byte with the number of its `pub`s, one with the index of this one, then all of them.
- Keys: `prk = HMAC-SHA256("SyncPlay 2 keys", ISK)`, then `HMAC-SHA256(prk, label + 0x01)` for the labels
  `confirm guest`, `confirm host`, `key guest to host`, `key host to guest`, `iv guest to host` and
  `iv host to guest`.
- `mac`: `HMAC-SHA256(confirm guest, "guest")` and `HMAC-SHA256(confirm host, "host")`.
- Frames: AES-256-GCM. The plaintext is the message followed by one byte, 0 for text (JSON) or 1 for binary;
  the 16-byte tag comes last. The nonce is the first 12 bytes of the direction's `iv`, with the number of
  the frame (from 0, big endian) XORed into the last 8. There is no additional data. A frame that does not
  open ends the connection.

`tests/links_tests.cpp` checks the exchange against the draft's test vector.

- A 1.x guest never sends `hello` and is served in plain text, as always.
- A 2.x guest sends a `ping` right after its `hello`. A 1.x host ignores the first and answers the second:
  then the guest goes on in plain text. It never does so when the invite says `v=2`.
- Without a code (a knock) the connection is encrypted, but nobody has proved anything.
- After an encrypted connection is up, a plain frame ends it.

- `v` in both `hello`s is 2. A guest that gets a higher one back gives up with `newer_version` ("needs a newer
  SyncPlay"). That is the guest's own finding: no server sends it as a `join_error`.

Both sides must spell the code alike for this: no spaces or dashes, `a`-`z` as capitals.

### Other ways to meet

Over the internet a room is found **by its generated code only**, never by its password: whoever watches a
public meeting server could try common words at home. Somebody who types a password is looked for on the
same network.

The same messages run over a WebRTC data channel (`network/p2p_link.*`, met through public meeting
servers, `network/rendezvous.*`). Rooms on the same network announce themselves by UDP on port 49153, or
39153 where Windows reserves the first (`network/lan_discovery.*`); the code is never announced, so
joining a found room is a knock.

### Invite links in 2.0

`syncplay://join?code=<code>&v=2&url=<lan address>&alt=<public address>&net=1`. `url` means what it
always did, so 1.x apps can use the link too. New and optional: `alt`, a second address (only while the
[router forwards a port](#the-router-port)); `v=2`, the host
speaks 2.x, so refuse a plain connection; `net=1`, the code can also be found over the internet.

### Limits

Checked by the server for every sender. What is over is dropped, or cut where that makes sense.

| What | Limit |
|---|---|
| Name | 64 bytes |
| Chat text | 8 KB; quoted text 480 bytes |
| Chat, reactions, typing, seen | 10 a second, 200 at once |
| `intent` | 20 a second, 60 at once |
| `presence`, `call` | 5 a second, 40 at once |
| `share_meta` | 1 a second, 30 at once |
| Voice | 120 packets a second, 60 at once |
| Wrong codes | 10 per address in 5 minutes; tries under way count too, at most 20 together |
| A whole `chat` or `intent` message | 64 KB, 4 KB |
| Messages waiting to be handled | 32 before joining, then 4096; more ends the connection |
| Brackets inside brackets | 16 levels |
| Connections | 256, of which 32 per address that have not joined |
| Shared files offered and not yet accepted | 8 per person, 64 in all, 4 GB together |
| Knocks | 8 waiting, 3 minutes each |
| Connected without joining | 30 s |
| Silence of a 2.x peer | 8 s (it pings every 2 s), then the connection is closed |

## For other implementations (Android)

A 1.3.2 client keeps working with 2.x peers without any change, as host and as guest. Everything above is
optional, and each part can be added by itself.

**What an unchanged 1.x client sees with a 2.x host**

- Codes of 8 characters instead of 6. Do not limit the input to 6, and accept a dash.
- Some extra fields in `state`, `file`, `chat` and other relayed messages. Ignore them.
- `state` every 1 s instead of every 1.5 s while playing.
- A pause when the host waits for somebody or a countdown runs. It is an ordinary `state`.
- No encryption, no internet road, no voice with 2.x peers when more than two people are in the room.
- `join_error` with the reason `closed` when the host closes the room. Any reason a client does not know means: stop.
- When nobody answers a 1.x call for 10 s, 2.x says that the Android app can't make voice calls. Nothing on the wire
  tells an Android app from 1.x for Windows.
- It has a `pid` and a place in everybody's list, and its actions are shown with its name.

- After the host has removed somebody or pressed "New code", the old code is dead. 2.x guests get the new one in
  `let_in`; a client that ignores it stays in the room, but cannot come back by itself after a lost connection.
- `too_many_attempts` can hit a guest who did nothing wrong, when somebody else behind the same address guessed.
  Whoever was inside before should wait and try again, not give up.

**What a 2.x guest does with a 1.x host**

- `hello` and `ping` before `join`. Ignore the first and echo the second, as 1.3.2 does. A host that does
  neither is used in plain text after 1.5 s.
- `caps`, `pid` in `join`. Ignore them.
- Nothing new after that, unless `peer_update` contains a `roster`.

**A good order for adding things**

1. `at` and `st` for exact sync. Needs `caps: ["v2"]`, a `pid`, and a `ping` at least every 2 s, or the
   host will take the client for dead after 8 s.
2. `act` and `by` for "Sara paused"; `roster` and `presence` for the list of people.
3. `chat_react`, `replyTo`, `typing`, `seen`.
4. `hello`. Before that a client can only join over a plain connection: it cannot use links with `v=2`,
   and it must not send its `pidKey`.
5. Voice (`V`), the host's film (`R`/`D`), the internet road.

A client that says `caps: ["v2"]` must be ready for all new types, and may ignore those it does not
know. It must understand `F`, because any large message may come in pieces.
