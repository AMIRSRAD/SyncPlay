# SyncPlay — Developer Understanding

How SyncPlay 2.0 works inside, written from the code. Where a document and the code differ, the code
is right.

> **One-line summary:** a Windows video player in which one person hosts a room and everybody else's
> film follows. The room server runs inside the host's app. Guests reach it over the local network,
> through a port on the router, or over a direct WebRTC connection arranged through public meeting
> servers. Between 2.x apps everything is encrypted.

The code and documents of 1.x are in the branch
[`syncplay-1.x`](https://github.com/AMIRSRAD/SyncPlay/tree/syncplay-1.x).

## Contents

| Doc | What it covers |
|---|---|
| [01-architecture-overview.md](01-architecture-overview.md) | The parts and how they talk, host and guest, the ways into a room, threads, build, data folder |
| [02-media-render-pipeline.md](02-media-render-pipeline.md) | mpv on Qt's Direct3D 11 device, picture quality, streams, timeline pictures, the host's film, glass |
| [03-subsystem-map.md](03-subsystem-map.md) | What each folder and file is for |
| [04-sync-algorithm.md](04-sync-algorithm.md) | How films are kept in step, for 2.x and for 1.x |
| [05-signaling-protocol.md](05-signaling-protocol.md) | Messages, joining, encryption, meeting servers, limits, notes for other implementations |
| [06-findings-and-issues.md](06-findings-and-issues.md) | Security rules, traps, known limits, unfinished parts |

[`v2/`](v2/) holds the working plans from which 2.0 was written. They explain why things are as they
are, but were not updated afterwards. `SyncPlayDoc.txt` in the root folder is the design of the first
version and describes nothing that exists today.

## At a glance

- **Stack:** C++20, Qt 6.11 Quick, libmpv (LGPL build), Direct3D 11, libdatachannel (WebSocket and
  WebRTC), OpenSSL, miniupnpc, Opus, SpeexDSP, miniaudio, nlohmann-json. yt-dlp is a separate program.
- **Model:** one host and up to 64 guests. The host's film leads; a guest's play, pause or jump is a
  request to the host.
- **Ways in:** WebSocket on the local network or through a forwarded port (49152 by default), and a
  WebRTC data channel for rooms over the internet.
- **Compatibility:** 1.3.x and the Android app can take part with what they know, unencrypted. See
  [05, For other implementations](05-signaling-protocol.md#for-other-implementations-android).
- **Platform:** 64-bit Windows 10 version 1809 or later.
