# SyncPlay — Developer Understanding

This folder documents how SyncPlay actually works, reconstructed by reading the
entire source tree. It reflects the **shipped code**, which in places differs
from `SyncPlayDoc.txt` (see [06-findings-and-issues.md](06-findings-and-issues.md)).

> **One-line summary:** A Windows-only "watch-party" media player. Peers watch the same
> source — either their *own local copy* of a file, or a stream URL the host shares
> (direct/HLS/DASH, or a YouTube-style page URL resolved by yt-dlp). Media never passes
> through a SyncPlay server. A host-authoritative
> session keeps playback (play/pause/seek/speed), chat, file sharing, and optional
> 1:1 voice in sync over a single plain-`ws://` relay the host runs.

## Contents

| Doc | What it covers |
|---|---|
| [01-architecture-overview.md](01-architecture-overview.md) | What it is, the relay model, host/guest roles, build, dependencies, project layout |
| [02-media-render-pipeline.md](02-media-render-pipeline.md) | libmpv software-render path, threading, D3D11 upload, yt-dlp page URLs, stream self-recovery |
| [03-subsystem-map.md](03-subsystem-map.md) | Module-by-module reference: every directory, its key files and symbols |
| [04-sync-algorithm.md](04-sync-algorithm.md) | `SyncState`, the drift-correction tiers, broadcast cadence, control intents, file verification |
| [05-signaling-protocol.md](05-signaling-protocol.md) | The JSON-over-WebSocket wire protocol: message types, fields, authorization, codes, peer roster, invite-link trust |
| [06-findings-and-issues.md](06-findings-and-issues.md) | Design-vs-reality drift, security issues, bugs, and performance notes |

## At a glance

- **Stack:** C++20, Win32 + Direct3D 11 (+ Direct2D/DirectWrite for text), Dear ImGui (vendored), libmpv (software render), libdatachannel (used *only* as a WebSocket impl), nlohmann-json, miniaudio.
- **Size:** ~17,700 lines across 54 source files (tests included); ~5,550 of them in `src/main.cpp`.
- **Transport:** host-run embedded WebSocket relay, default port **49152**, no TLS.
- **Model:** one host + N guests. Sync, chat, reactions, the peer roster and file sharing
  are all multi-guest; **only voice** is limited to 1:1 (server-enforced).
- **Platform:** Windows only — everything is gated behind `if(WIN32)` and uses Win32/D3D/DWM/WIC APIs.
