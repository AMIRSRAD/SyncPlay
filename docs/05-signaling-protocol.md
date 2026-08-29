# 05 — Signaling / Relay Protocol

## Transport

- **WebSocket only**, over plain `ws://` (no `wss://`/TLS). Implemented with
  libdatachannel's `rtc::WebSocket` (client) and `rtc::WebSocketServer` (host).
  No `rtc::PeerConnection` / `rtc::DataChannel` anywhere — libdatachannel is used
  *purely* as a WebSocket library.
- Every message is a **JSON text frame** with a `"type"` field and a `"code"`
  field (the server stamps/overwrites `code` when relaying). Binary payloads
  (voice PCM, file chunks) are **base64-encoded inside the JSON**.
- Default port **49152**. The server always binds `0.0.0.0` (the "preferred
  interface" setting only affects the advertised URL, not the bind — see
  [06-findings-and-issues.md](06-findings-and-issues.md)).

## Roles & sessions

- A `Session` is a room keyed by one or more **codes** (aliases share one Session),
  holding one **host** socket and N **guest** sockets, plus a `mode` (always coerced
  to `"relay"`).
- **Codes** are 6 uppercase chars from `ABCDEFGHJKLMNPQRSTUVWXYZ23456789` (omits
  `0/O/1/I`), generated with a `thread_local mt19937` in `generateCode()`.
- A guest joins by sending `join` with the code; the first peer claiming `role:"host"`
  on a code becomes the authority. If a later real host joins an existing code, the
  server closes the previous host socket.

## Message types

| `type` | Direction | Fields (besides `type`,`code`) | Meaning |
|---|---|---|---|
| `join` | client → server | `role`, `mode`, `name` | Join/identify on a session (`name` = display nickname) |
| `state` | host → guests | `timestamp`, `playing`, `speed`, `seq`, `lat` | Authoritative playback state (+ host one-way latency) |
| `file` | host → guests | `size`, `duration`, `hash` | Source identity for verification (local hash or `url:<link>`) |
| `open_url` | host → guests | `url` | Host is sharing a network stream URL (guest consent-prompts) |
| `chat` | any → others | `text`, `sender`, `id` | Chat message |
| `reaction` | any → others | `emoji` | Ephemeral floating emoji reaction (≤ 16 bytes) |
| `buffering` | any → others | `sender`, `active` | Peer's stream cache ran dry / recovered (never queued offline) |
| `intent` | guest → host | `action`, `value` | Control request (play/pause/seek/seek_delta/speed) |
| `ping` | client → server | `t` | RTT probe (echoed back) |
| `pong` | server → client | `t` | Echo of `ping` (RTT = now − t) |
| `share_meta` | sender → others | `id`, `name`, `size`, `totalChunks`, `sender` | Start of a file transfer |
| `share_chunk` | sender → others | `id`, `index`, `data` (base64) | One file chunk |
| `share_done` | sender → others | `id`, `sha1?` | End of transfer (+ optional checksum) |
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

## Server authorization rules (`onTextMessage`)

- Only **guests** may send `intent`.
- Only the **host** may send `file` and `open_url`.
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

Three things this deliberately does **not** do:

- **It is not started at startup.** The lookup discloses the user's IP to a third party,
  so it only runs when the user explicitly asks for an internet link.
- **It does not make the host reachable.** The address is only half the problem: inbound
  TCP on the signaling port still has to arrive, which needs a port forward (or UPnP,
  not implemented). The UI says so rather than implying the link will just work.
- **It does not replace the LAN link.** Both are offered; substituting the public address
  everywhere would break the LAN case, where it is usually unroutable from inside.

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
- `onTextMessage` parses with `nlohmann::json::parse(..., false)` and dispatches by
  `"type"`, base64-decoding voice/share payloads.

## Voice frames

Raw **s16 / 48 kHz / mono PCM**, base64-encoded into `relay_voice_frame` — **not**
Opus or any codec, and **not** SRTP. This is bandwidth-heavy (~768 kbps before
base64's ~33% inflation). No jitter buffer beyond a 64-frame hard cap in both
directions (overflow silently drops frames). See `relay_voice` in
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

## Security model (as implemented)

- No TLS, no authentication beyond knowing the 6-char code (code space 32⁶ ≈ 1.07e9,
  no rate limiting).
- Anyone who can reach the port and present a valid code joins. The host must expose
  an inbound TCP port (firewall rule).
- Treat it as **trusted-LAN-only**. The design doc's "encrypted channel" / "no
  metadata on server" claims do not hold for this relay path.
