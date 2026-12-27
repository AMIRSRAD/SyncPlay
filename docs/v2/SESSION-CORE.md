# Session core: what 2.0 adds

Portable C++ (`core/ network/ sync/`), no Qt. The Qt layer (`src/session`) talks only to
`SyncSession`. 1.x behaviour and messages stay exactly as documented in `docs/04` and `docs/05`.

## 1. Getting in: one code, several roads
The host always runs the relay server from 1.x inside its own process. A guest races every road it
knows and keeps the first that joins; the losers are closed.

| Road | How | Encrypted |
|---|---|---|
| LAN | `ws://<lan ip>:<port>` from the invite, or found by discovery | secure channel (2.x) |
| Direct | `ws://<public ip>:<mapped port>` (UPnP) | secure channel (2.x) |
| Internet | WebRTC data channel (`rtc::PeerConnection`), set up through public meeting servers | DTLS + checked against the code |

`rtc::WebSocket` and `rtc::DataChannel` are both `rtc::Channel`; the server handles peers as
`std::shared_ptr<rtc::Channel>` so every feature works on every road.

**Codes.** 8 characters from the 1.x alphabet, shown `K7M2-QX4P`. Dashes, spaces and case never
matter. 6-character codes of 1.x hosts still work with an address or a link. Room passwords keep
working on LAN and with an address, never over the internet: there they could be guessed. A code can be
kept for the next rooms instead (`keepCode`).

**Meeting (rendezvous).** `scrypt(code)` (N=2^15, r=8, p=1, fixed app salt) gives 64 bytes: the
public topic, and a key. Offers/answers/addresses are AES-256-GCM boxes under that key, with a
timestamp and nonce against replay. Meeting servers see random topics and noise, never the code, names or media.
Several independent public servers are used at once (MQTT over WSS and WebTorrent-tracker style), behind
one `Rendezvous` interface, so one being down or blocked does not matter. The host stays subscribed while its
room is open; guests publish an offer request and get an answer with ICE candidates (non-trickle or
batched). The DTLS fingerprint travels inside the sealed box, so a meeting server cannot sit in the middle.
STUN: several public servers. No TURN: when both routers refuse, say so and suggest the direct road.
Everything here is off when `internetRooms` is off, and in `SYNCPLAY_TEST` mode only a local fake is used.

**LAN discovery.** UDP broadcast/multicast on port 49153, or 39153 where Windows reserves that one (small JSON, magic + version, rate limited).
Host answers queries and announces every 3 s: room name, film title, people, port, a room id. The
code is never announced: joining a found room sends a knock (`join` with `knock:true`), the host sees
"Nima wants to join" and lets them in or not.

**Secure channel over WebSocket.** 2.x guest's first frame is `hello {v, sid, pub}`. The key
exchange is CPace on X25519, so nobody can test guesses of the code against a recording. The host replies `hello`
with one `pub` for each secret it accepts (code, password, nothing for a knock). Both derive the keys with
HMAC-SHA256 from the CPace result and prove them (`confirm` MACs; details in `docs/05`, Encryption),
then every frame is AES-256-GCM binary with a counter. A 1.x guest never sends `hello` and stays plain; a 1.x host never answers, so the guest falls back after 1.5 s
only when the invite/road says nothing about 2.x (`v=2` in the link forbids falling back). Host's own loopback client is plain.

## 2. New wire messages (2.x; old peers ignore them)
`join` gains `caps:["v2"]` and `pid` (16 hex, random per app run, survives reconnects), `knock`.
The server only sends new types to peers with `caps`.

| type | direction | fields |
|---|---|---|
| `peer_update` | + | `roster:[{pid,name,host,v2,away}]`, `hostPid` |
| `join_error` | + reasons | `removed`, `declined`, `waiting` (knock pending), `room_full`, `closed` (the host closed the room for good) |
| `chat` | + | `pid`, `film` (s), `replyTo:{id,sender,text≤120}`, `image` (share id shown inline) |
| `chat_react` | any → others | `id, emoji, on, pid` |
| `typing` | any → others | `pid, on` |
| `seen` | any → others | `pid, id` |
| `presence` | any → others | `pid, ready, file, time, call, muted, ping` on change and every 5 s |
| `state` | + | `at` (server clock ms when captured), `by`/`act`/`val` when a person caused it |
| `pong` | + | `st` (server clock ms) |
| `intent` | + | `pid` (server stamps it) |
| `countdown` | host → all | `at` (server clock ms when playback starts), `from` (s) |
| `file` | + | `name`, `stream` (id, when guests may stream it) |
| `call` | any → others | `pid, on, muted` |
| binary `V` | any → others in the call | 1 byte type, 8 bytes pid, 2 bytes seq, Opus |
| binary `R`/`D` | guest → host / host → that guest | range request (id, offset, length, request no) / data |

Limits: strings, list sizes and rates are checked on receipt; the server stamps `pid`, never trusts it.
Per-peer send order: control > voice > chat > ranges > shares; big transfers never delay `state`.

## 3. Better sync
- Clock: guest keeps the offset to the server clock from the lowest-RTT pings of the last minute, so
  `age = serverNow - state.at` replaces "half the round trip". 1.x peers keep the old estimate.
- 2.x hosts send state every 1 s while playing. Same drift tiers as 1.x, but the soft correction is proportional
  and must not hunt; target steady error < 40 ms on a LAN, < 80 ms over the internet.
- `waitForEveryone`: the host pauses for a 2.x guest that buffers > 1 s and resumes when all are ready
  (never longer than 30 s for one person; then carries on and says so).
- `countdown`: everyone starts at the same server time.

## 4. Watching the host's file
`file.stream` announces it. The guest opens mpv on a `RemoteFile` whose reads become range requests: 256 KB pieces, up to 8 in
flight, sliding window sized from measured speed, 64 MB memory cache + read-ahead, re-requests after a
reconnect. The host serves only the file it is playing now, from the server side of its own process,
round-robin between guests and never starving `state`. Works for any guest count the upload allows; the
guest reports `buffering` like for any stream.

## 5. Staying up
Reconnect with backoff keeps the room, chat and position. If the network changes (Wi-Fi → cable, sleep/wake)
all roads race again. The host's room survives its own blips and an app restart within 10 minutes reopens the same code.
Half-open connections are found by ping silence (8 s) rather than TCP timeouts.
