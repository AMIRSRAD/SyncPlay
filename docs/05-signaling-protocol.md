# 05 — Signaling / Relay Protocol

## Transport

- **WebSocket only**, over plain `ws://` (no `wss://`/TLS). Implemented with
  libdatachannel's `rtc::WebSocket` (client) and `rtc::WebSocketServer` (host).
  No `rtc::PeerConnection` / `rtc::DataChannel` anywhere — libdatachannel is used
  *purely* as a WebSocket library.
- Every message is a **JSON text frame** with a `"type"` field. Relayed messages also
  carry `"code"` (the server stamps/overwrites it). `ping`, `peer_update`, `join_error`
  and `share_flow` have no `code`; `pong` echoes the `ping`. Binary payloads
  (voice PCM, file chunks) are **base64-encoded inside the JSON**.
- Default port **49152**. The server always binds `0.0.0.0` (the "preferred
  interface" setting only affects the advertised URL, not the bind — see
  [06-findings-and-issues.md](06-findings-and-issues.md)).

## Roles & sessions

- A `Session` is a room keyed by one or more **codes** (aliases share one Session),
  holding one **host** socket and N **guest** sockets, plus a `mode` (always coerced
  to `"relay"`).
- **Codes** are 6 uppercase chars from `ABCDEFGHJKLMNPQRSTUVWXYZ23456789` (omits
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
mixed-version sessions still work. `id` also keys future reply/reaction features.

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

## Server authorization rules (`onTextMessage`)

- Only **guests** may send `intent`.
- Only the **host** may send `state`, `file` and `open_url`.
- Malformed messages (bad JSON, wrong field types) are dropped, never fatal.
- `ping` is echoed as `pong` to the sender (works pre-join, so latency is known
  before the first `state`).
- `state` / `file` / `chat` / `reaction` / `open_url` are rejected outside `relay`
  mode (the only mode).
- `relay_voice_*` requires **≤ 1 guest** (point-to-point voice) and routes
  host ↔ the single guest.
- Fan-out: `state`/`file`/`open_url` host → all guests; `chat`/`reaction`/`share_*`
  host → all guests and guest → host + other guests.

## App-wide proxy

When the "Use system proxy" setting is on, the app reads the Windows proxy
(`net_proxy`) and applies it everywhere it touches the network: the signaling
WebSocket (`SignalingClient::setProxy`, **loopback exempt** so self-hosting works),
mpv's `http-proxy` for stream playback, and the WinHTTP helpers (update check,
OpenSubtitles). Off by default — all connections are then direct.

## Invite links

`syncplay://join?code=<code>&url=<ws-url>` deep links (produced by "Copy Session
Link", registered per-user at startup and by the installer). See
[03-subsystem-map.md](03-subsystem-map.md).

**The `url` is untrusted.** A link can come from any web page, chat message or QR
code, and joining makes that relay authoritative over local playback (it drives
play/pause/seek/speed, injects chat, and can raise the `open_url` prompt).
`ParseSyncplayLink` therefore rejects any `url` that is not `ws`/`wss`/`http`/`https`
or exceeds 2048 bytes, and **neither entry path joins on its own** — both the
cold-start and the already-running (`WM_COPYDATA`) paths stage the invite behind a
consent dialog naming the host and code, which additionally warns when accepting
would disconnect an active session. A reimplementation should gate invites the same
way; the browser's own "open this app?" prompt names the application, not the relay.


### LAN vs internet links

`serverUrl()` deliberately advertises a **private LAN address** — correct for the common
case, useless to someone off the network. "Copy internet link" (host only) builds the
same deep link against the public address instead, discovered on demand by asking a
plain-text IP echo service over HTTPS (`core/public_ip.cpp`, IPv4 endpoint first).

The same action asks the router to forward the port (`core/port_mapping.cpp`, UPnP). The
router's own WAN address, when public, is preferred over the echo service's answer, which
is wrong while a VPN or proxy is on. The link carries the router's outside port, which can
differ from the local one.

- **Nothing runs at startup or on "host".** One step discloses the user's IP to a third
  party and the other exposes a port, so both need an explicit click.
- **Reachability is reported, not assumed.** No UPnP, a refusal, and a router without a
  public address (CGNAT / double NAT) each show what to do instead. A full-tunnel VPN on
  the host looks like "no UPnP": it captures traffic to the router too.
- **It does not replace the LAN link**, whose address is usually the only one that works
  from inside the network.

**Port fallback.** The configured port (49152) is tried first, then 28252–28254, then any
free one. Links carry the port, so guests need nothing. The server checks that the port is
free before binding, because the WebSocket library's `SO_REUSEADDR` would otherwise let two
Windows programs share it silently.

An IPv6 result is bracketed (`ws://[2a00:…]:49152`) — unbracketed colons in a URL
authority parse as a port separator.

## Client robustness

- All libdatachannel callbacks (`onOpen/onClosed/onError/onMessage`) are pushed onto
  a `core/TaskQueue` and processed on the owning (UI) thread via `pumpEvents()`,
  so message handling and session-map mutation are single-threaded.
- A monotonic **`m_generation`** counter is captured per connection; callbacks from a
  superseded socket (after reconnect) are dropped.
- Outbound messages are buffered (`queueOrSend`/`flushPending`) until the socket is
  connected **and** joined **and** has a code.
- `rtc::WebSocket::send()` **throws** when the peer has just gone, even right after an
  `isOpen()` check. Every send goes through `SafeSend` (`network/safe_send.h`); before
  1.3.1 one guest dropping at the wrong moment could end the host's app.
- A guest that never got in leaves the session with a message ("Could not reach the
  host…"). Once it has joined, drops are retried with backoff instead.
- `onTextMessage` parses with `nlohmann::json::parse(..., false)` and dispatches by
  `"type"`, base64-decoding voice/share payloads.

## Voice frames

Raw **s16 / 48 kHz / mono PCM**, base64-encoded into `relay_voice_frame` — **not**
Opus or any codec, and **not** SRTP. This is bandwidth-heavy (~768 kbps before
base64's ~33% inflation). Received audio waits in a `VoiceQueue`: when more
than 250 ms is waiting, the oldest is skipped down to 80 ms, so a network hiccup does not
leave the call permanently behind. See `relay_voice` in
[03-subsystem-map.md](03-subsystem-map.md).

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
ignore it still work, but a peer more than 256 MB behind misses chunks and its transfer fails.
A sender that reconnects starts unpaused.

## Security model (as implemented)

- No TLS: chat, voice and shared files can be read by anyone on the network path.
- Guests need only the code (32⁶ ≈ 1.07e9) or the session password. After 10 wrong codes an
  address is refused for 5 minutes, even with the right code (`too_many_attempts`).
- Only the holder of the `hostKey` can act as host.
- The host must accept an inbound TCP port (firewall rule).
- Treat it as **trusted people only**, and use a VPN over the internet for privacy. The design doc's "encrypted channel" / "no
  metadata on server" claims do not hold for this relay path.
