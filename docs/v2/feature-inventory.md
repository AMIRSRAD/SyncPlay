# SyncPlay 1.3.2 feature inventory

The checklist SyncPlay 2 is measured against. Source: SyncPlay 1.3.2 (commit 36f2a69).

How to read it
- `(1946)` = line in `src/main.cpp`. `P 658` = `ui/panels.cpp`. `PL 574` = `platform/platform.cpp`. `SS 409` = `sync/sync_session.cpp`. `SM` = `sync/sync_manager.cpp`. `AS 67` = `ui/app_state.cpp`. Other files are named. Lines are approximate.
- Text in "quotes" is the exact user-facing text. A toast's lifetime is written like `[2.5s]`.
- **[tested]** = checked against the real libmpv (v0.41.0-747-g7d245fd10, software render API) with a small script. Everything else comes from reading the code; the app was not run.
- **[broken]** = the control or option exists in 1.3.2 but has no effect. v2 should make it work, not copy it.

---

## 1. Keyboard

Active only when no text field, active item, focused widget or popup owns the keyboard (4638). Key repeat applies to all of them.

| Key | Action | Condition | Source |
|---|---|---|---|
| Space | Play / pause | media loaded | 4668, `togglePlay` 2150 |
| M | Mute / unmute | media | 4670, `toggleMute` 2187 |
| Left / Right | Seek -5 s / +5 s | media | 4672, `seekBy` 2345 |
| Ctrl+Left / Ctrl+Right | Seek -10 s / +10 s | media | 4672 |
| Up / Down | Volume +5 / -5 | media | 4676, `applyVolume` 2174 |
| Ctrl+Up / Ctrl+Down | Volume +10 / -10 | media | 4676 |
| Ctrl+U | Open URL dialog | always | 4650 |
| Ctrl+V | Offer to stream a link from the clipboard | always | 4652 |
| F1 | Show / hide the shortcuts window | always | 4646 |
| Esc | Close the shortcuts window; else leave fullscreen | | 4648, PL 577 |
| F11 | Toggle fullscreen | handled in WndProc, works in text fields too | PL 574 |
| Alt+Enter | Toggle fullscreen; probably never fires (tested in WM_KEYDOWN, Windows sends WM_SYSKEYDOWN) | | PL 574 |
| Enter | Send chat message / confirm URL dialog / confirm stream prompt / submit join code | in that field or dialog | P 2785, 4985, 5023, P 914 |
| Esc | Cancel in URL dialog, stream prompt, invite prompt (= Ignore) | | 4985, 5029, 5090 |

- Ctrl+V takes the first clipboard line, trims spaces and quotes, max 2047 characters, must contain `://` and not be `syncplay://` (4652).
- Shift while dragging the timeline = fine seek at 0.25x (3740).
- Keyboard focus navigation is switched off on purpose so arrows stay playback keys (1177).
- F10 / Alt menu activation is suppressed: SC_KEYMENU (PL 492).
- Tooltips promise two keys that do not exist: "Open (Ctrl+O)" (3549) and "Stop (S)" (4105). v2 should implement them.
- Tooltips "Back 10s (Left)" / "Forward 10s (Right)" are wrong: the arrows move 5 s (4120, 4142).
- Shortcuts window text, "Keyboard Shortcuts" (5202-5213): Space "Play / Pause"; M "Mute / Unmute"; Left / Right "Seek ±5s  (Ctrl: ±10s)"; Up / Down "Volume ±5  (Ctrl: ±10)"; Ctrl+U "Open network URL"; F11 or Alt+Enter "Toggle fullscreen"; Esc "Exit fullscreen"; Double-click video "Toggle fullscreen"; Right-click video "Player menu"; Enter (in chat) "Send message"; F1 "Show / hide this help". Ctrl+V is missing from it.

### Media keys
- WM_APPCOMMAND: play, pause and play/pause all toggle; next and previous step the playlist (PL 605-625). Reaches the app only when Windows sends the message to its window. No SMTC (no lock-screen or flyout entry).

## 2. Mouse, window and chrome

### Gestures
- Double-click the video: toggle fullscreen; also works on the idle screen (4684).
- Right-click release on the video: player menu (4686).
- No action for single click, wheel or middle click.
- Volume slider and timeline are drag controls; panels resize by edge (see 9 and 11).

### Context menu (4693-4850)
- "Open"; "Open URL..." (Ctrl+U).
- With media: "Open Subtitles"; "Play" / "Pause"; "Stop"; "Seek -10s"; "Seek +10s".
- "Playback Speed": 0.50x, 0.75x, 1.00x, 1.25x, 1.50x, 2.00x, current one checked.
- "Aspect Ratio": Auto, 16:9, 4:3, 21:9, 1:1, current one checked.
- "Subtitles": "Enabled" (check), "Open Subtitle File".
- "Panels": Chat, Voice Call, Session, Subtitles, Settings, Playlist, Chat Sidebar Mode.
- "Keyboard Shortcuts" (F1); "Windowed" / "Fullscreen".
- "Copy Session Link": "Session link copied" / "No session link". "Copy Internet Link": host only.

### Window
- Client area 1280x720, centred, always; size, position and maximised state are not remembered (1110).
- Borderless with custom chrome; rounded corners and no system border via DWM (PL 85-92).
- Shown only after the first frame is on screen (1165, 5484). See Traps.
- Title string "SyncPlay (Win32 + ImGui)" (1122) is what Alt+Tab and the taskbar show; v2 should show the media title or "SyncPlay".
- Per-monitor DPI v2; all fonts and sizes rebuilt live on WM_DPICHANGED (1020, 2444, PL 449).
- Maximise respects the work area, taskbar included (PL 434).
- Icon: exe resource, then `assets\SyncPlay.ico`, then the png with rounded corners (1074-1163).

### Title bar (3256-3377)
- Hidden in fullscreen. App icon + "SyncPlay" left; centred media title or "No media"; Minimize, Maximize / Restore, Close right.
- Drag anywhere free = move (HTCAPTION, so snap and double-click maximise work); resize borders scale with DPI (PL 496-540).

### Fullscreen (PL 94-144; 2873-2886)
- Borderless TOPMOST on the nearest monitor; the window is hidden while its style changes; placement and maximised state are restored on exit. DWM transitions and rounded corners are off while fullscreen.
- UI fades out and in around the switch, 6 per second.
- Controls are a centred compact bar, max(640, 60 %) wide; windowed they span the full width (3671).

### Auto-hide (3388-3444)
- Any pointer move over 1 px keeps the chrome for 3.0 s.
- Pointer over the top 90 px or the bottom strip keeps it 2.5 s.
- Windowed: the bottom bar is always visible. Fullscreen: it also stays while scrubbing or a popup is open.
- Fade .06 in / .025 out per frame; docks .05 / .02.
- The mouse cursor is never hidden, not even in fullscreen (missing; v2 should hide it with the chrome).

### Top bar (3530-3645)
- "Open (Ctrl+O)"; Subtitles (with media); Fullscreen / Window (F11); Voice call (tooltip "Voice call active" during a call); Chat; Session; Settings.
- Chat badge: dot for 1 unread, the number for 2-9, "9+" above (3599-3612).
- Only one right-side panel is open at a time; opening one closes the others (3484-3506). Chat as a sidebar follows the same rule.

### Look
- Dark glass panels over a blurred copy of the video, 10 px radii, Segoe UI, Segoe MDL2 icons. The owner rejected a visual overhaul before: keep the original look and preview UI changes.
- Dynamic accent: UI tint follows the video's dominant colour (3446-3478). Every 8th pixel weighted by saturation; saturation held in .45-.80, value in .70-.95; grey frames (saturation <= .06) skipped; 2 s easing. Manual accent changes ease in .14 s (`applyAccent` 1561).
- Blur is computed only when glass is on (`render/render_sw.cpp` 15).
- Micro-animations: panel slide-in, button press scale, chat message entrance.

## 3. Opening media

### Dialogs (`platform/file_dialog.cpp`, centred on the owner window)
| Title | Filter | Multi | Result | Source |
|---|---|---|---|---|
| "Open Video" | `Video Files` `*.mp4;*.mkv;*.avi;*.mov;*.webm` / `All Files` `*.*` | no | `loadfile` replace, "Loaded file" [2s] | `openVideo` 1915 |
| "Open Subtitles" | `*.srt;*.ass;*.vtt` / All Files | no | `sub-add <path> select`, "Loaded subtitles" [2s] | `openSubtitles` 2008 |
| "Add to Playlist" | same as Open Video | yes | append; first one plays if the queue is empty | P 1042-1062 |
| "Add Shader" | `*.glsl;*.hook` / All Files | no | see 7 | P 396 |
| "Share File" | All Files | no | see 12 | `browseShareFile` 2133 |

### Drag and drop (2452-2472, PL 296-406)
- Dragging over the window shows "Drop to play" / "Multiple files are added to the queue" (5255).
- First file replaces what is playing, the rest are appended. Toast "Loaded file" [2s] or "Queued N files" [2s].
- Every dropped item is treated as media: a subtitle file loads as a media file, folders and dragged links are not handled (v2 should handle all three).
- Falls back to WM_DROPFILES if OLE registration fails (PL 557, 1129).

### Command line and single instance
- First instance uses only `argv[1]`: a file, or a `syncplay://` link (2362-2392). Extra files are ignored.
- Second instance with arguments sends every argument to the first by WM_COPYDATA (`dwData` 0x53504C31 'SPL1', UTF-16 with NUL, 3 s timeout, SMTO_ABORTIFHUNG), restores and focuses it, exits 0 (1027-1056). If sending fails it opens normally.
- Second instance without arguments opens a normal second window (used for testing sessions).
- Mutex `Local\SyncPlay_SingleInstance`; window class `SyncPlay`. **Trap for the transition:** a v2 window with another class cannot receive files from a running 1.x and vice versa.
- Receiver (2474-2517): first file plays if the queue is empty, else all are appended: "Added to queue" [2s] / "Queued N files" [2s]. A `syncplay://` argument goes to the consent prompt.

### Open with (`RegisterOpenWith` 705-739, called 1544-1560)
- HKCU ProgID `SyncPlay.Video` ("SyncPlay Video"), `Applications\SyncPlay.exe` (FriendlyAppName "SyncPlay", ApplicationDescription "SyncPlay media player"), OpenWithProgids + SupportedTypes for .mp4 .mkv .mov .avi .webm.
- Never takes over the default player. Written only when not yet registered or the exe path changed (`openWithRegistered`, `openWithExePath`).
- The shell is told about it from a background thread (see Traps).

### syncplay:// links
- Registered under HKCU on every start (`RegisterSyncplayProtocol` 993); the installer also registers it (HKA).
- Format `syncplay://join?code=<enc>&url=<enc>` (`buildInviteLink` 2043). Parser accepts either order and a trailing slash (`ParseSyncplayLink` 956).
- `url` must be ws, wss, http or https, at most 2048 characters, no CR / LF / TAB (`IsValidRelayUrl` 940). A bad URL rejects the whole link. No URL: uses the saved server, or "Invite link has no server URL" [3s] (2390).
- Never joins without consent (5037-5099): "Join this watch party?", "Host: <url>", "Code: <code>", "The host controls playback on this computer while you are in the session.", and if in a session "This will disconnect you from your current session." Buttons "Join" / "Ignore", Esc = Ignore. Then "Joining session <code>" [3s] and the Session panel opens.

### Network streams
- Entry points: Ctrl+U dialog, Ctrl+V, idle-screen field, chat "Stream" chip, continue-watching card, host's shared stream.
- URL dialog (4931-5003): "Open URL", hint "https://example.com/video.mp4  -  or an HLS .m3u8 link", "Direct media links and HLS/DASH streams.", "Open" / "Cancel". Needs `://`, not `syncplay://`.
- Paste prompt (5005-5035): "Stream this link?", the URL, "Stream" / "Cancel".
- Page link without yt-dlp: "Install yt-dlp to play <host> links" [7s] and nothing else happens (`openNetworkUrl` 1946-1956).
- Otherwise "Opening stream" [2.5s]; when hosting, the URL is offered to the guests.
- "Direct" means (`IsDirectMediaUrl` 845): .mp4 .mkv .webm .avi .mov .m4v .m3u8 .mpd .ts .mp3 .flac .aac .ogg .opus .wav .m4a (query stripped), or contains .m3u8 / .mpd, or scheme rtmp, rtsp, udp, rtp, srt. Everything else needs yt-dlp.

### yt-dlp (`FindYtDlpPath` 874-903)
- Names yt-dlp.exe, yt-dlp_x86.exe, youtube-dl.exe. Order: `<exe>\tools`, `<exe>`, `%APPDATA%\SyncPlay\tools`, `%APPDATA%\SyncPlay`, PATH. The installer ships it in `tools\`.
- Format `bestvideo[height<=?1080]+bestaudio/best[height<=?1080]/best`: above 1080p separate video-only streams stuttered.
- Found / not found is logged once logging is configured (1537).
- No quality menu, self-update or cookies in v1.

### Playlist (`DrawPlaylistPanel` P 979-1257)
- Is mpv's own playlist. "N item(s)", "Add", "Clear"; empty state "Queue is empty" / "Drop files on the window or click Add".
- Row title: mpv title, else file name, else "Item n". Current row highlighted.
- Double-click or the hover play button plays (`playlist-play-index`); hover remove ("Removed from playlist" [1.2s]); drag to reorder (`playlist-move`).
- Clear keeps the item that is playing ("Playlist cleared" [1.5s]).
- Added: "Added to playlist" / "Added N to playlist" [1.5s].
- Prev / next buttons, taskbar and media keys: "Previous item" / "Next item" [1.5s], "No previous item" / "No next item" [1.2s] (2432, 2440, 4114, 4151).
- No shuffle, repeat, save / load, or automatic next file from the folder.

## 4. mpv set-up

### Options before init (1436-1535) — all accepted **[tested]**
| Option | Value | Why |
|---|---|---|
| vo | libmpv | Embedded render API |
| vid | auto | |
| hwdec | auto-copy-safe | Plain auto-safe picks zero-copy modes the *software* render API cannot use, so mpv silently decoded on the CPU. **With v2's D3D11 render API this reason is gone; choose again** |
| keep-open | yes | Last frame stays at the end. See the end-of-file trap |
| save-position-on-quit | yes | Resume |
| watch-later-dir | `%APPDATA%\SyncPlay\watch_later` | |
| watch-later-options | start | Volume and speed are managed by the app's own config; otherwise mpv restores per-file values over them |
| cache | yes | |
| network-timeout | 30 | A stalled read otherwise blocks forever: playback freezes and even play / pause stops responding |
| stream-lavf-o | `reconnect=1,reconnect_streamed=1,reconnect_on_network_error=1,reconnect_delay_max=15` | Short drops heal inside ffmpeg |
| ytdl | yes if yt-dlp found, else no | libmpv defaults to no |
| ytdl-format | see 3 | |
| script-opts | `ytdl_hook-ytdl_path=<path>` | |
| http-proxy | system proxy if the setting is on (1519-1524) | Set before the update check, live-switchable (P 476-484) |

- Then volume (clamped 0-100) and speed (if > 0) from config (1531).

### Properties written at run time
- pause, time-pos, speed, volume; brightness, contrast, saturation, gamma, hue; tone-mapping, tone-mapping-param, target-peak; glsl-shaders (`change-list`); sub-* (section 6); sid, aid, audio-device, audio-delay, video-aspect-override.

### Commands
- loadfile (replace / append), stop, seek (`absolute`, `absolute+exact`, async), sub-add … select, playlist-next / -prev / -play-index / -remove / -move / -clear, change-list, write-watch-later-config (async).

### Events and state
- Events used: END_FILE, FILE_LOADED, PLAYBACK_RESTART (2519-2650). No `mpv_observe_property`; everything else is polled each frame.
- Polled: pause, duration, time-pos, paused-for-cache, cache-buffering-state, volume, speed, playlist-count, playlist-pos, playlist, seeking, path, media-title, track-list, audio-device-list, sub-visibility, sid, aid, video-aspect-override.
- Subtitle style is re-applied on every FILE_LOADED (2583).

## 5. Playback

- Transport: Stop, Previous, -10 s, Play / Pause, +10 s, Next (4081-4180). Disabled without media.
- Mute = volume 0, remembering the last volume (`toggleMute` 2187). Volume 0-100; mpv's 130 is not reachable. Toasts "Volume N%", "Muted".
- Speeds 0.5, 0.75, 1, 1.25, 1.5, 2 (3938-4005), toast "1.25x". Saved in config and restored at next start.
- Toasts "Play" / "Pause" on local toggles.
- Seek badge on the video accumulates presses in the same direction within 0.8 s, e.g. "+15s" (2321, 5285-5346), plus a "+5s" toast.
- Aspect Auto / 16:9 / 4:3 / 21:9 / 1:1 via `video-aspect-override` (-1 = Auto) (4006). Not saved.
- As a guest, transport actions become requests to the host: "Play requested", "Pause requested", "Requested 1.25x", "Seek requested" (`requestOnly` 2145). Playlist next / previous / stop are *not* gated and act locally.

### Timeline (3724-3926)
- Time label follows the pointer instantly while hovering.
- Dragging: async keyframe seeks every 3rd frame for preview; on release an exact seek and "Seeked" [1.5s], unless the last preview landed within 0.02 s.
- Guest: no local preview while dragging; one request on release, "Seek requested" [1.5s].
- While connected, the knob carries a sync-state dot.
- Elapsed / total time shown; live streams have no duration.

### Resume and continue watching
- mpv watch-later per file; position also written every 5 s while duration > 0.01 and position > 5 s, so it survives crashes (2755-2772).
- Local resume toast "Resumed from <t>" [2.5s] if position > 5 s (2635). Streams resume through the app's own list: "Resumed at <t>" [2.5s] (2611).
- `recentMedia`: max 8, newest first (`updateRecentMedia` 2105-2131). Titles from mpv's media-title when it differs from the path, because page links are unreadable.
- Idle screen shows up to 4 cards; skips positions under 30 s or over 97 %, and local files that no longer exist (2896-2960).
- Card (3101-3198): title, "<t> left" (or "at <t>" when the duration is unknown), "  -  <host>" for streams, progress bar. Click: file → load, watch-later restores; stream → open and seek if > 5 s. Hidden if the window is too short.
- Known slip: opening a file rewrites its stored position to 0 or the current one until the next 5 s save.

### Idle screen (2961-3099)
- Gradient, app icon, "Open a file  -  or drag it here", URL field "Paste a stream link  (mp4, mkv, HLS ...)", "Stream", "Create session", "Join session", "Continue watching".
- Create and Join both only open the Session panel, not the matching mode.

### Streams: self-recovery (1826-1996, 2410-2704)
- `reconnectStream` (1971): at most 5 tries, wait min(10, 2^(n-1)) s; the budget refills once the position moves by > 0.05 s; then "Stream lost - press play to retry" [6s], and Play re-arms: "Reconnecting stream" [2.5s].
- Triggers: END_FILE error "Stream error - reconnecting" [3s]; early end (live, or EOF more than 2 s before the end) "Stream interrupted - reconnecting" [3s]; position frozen 25 s while it should play "Stream stalled - reconnecting" [3s].
- File error: "Failed to open: <mpv error>" [4.5s] (2535).
- Live = position > 0.5 s with no duration. Live streams rejoin the live edge; a reload never seeks them.
- VOD reloads resume at `streamResumeTarget`, with a 10 s deadline after which the real position is reported (2578-2653).
- While opening, reconnecting or resuming, the host's state broadcast is suppressed; guests keep playing (2410-2414).
- Reconnects bypass the share prompt so guests are not asked again (`loadStreamUrl` 1932).
- Early-end recovery never fires for a single stream because of `keep-open` **[broken, tested]**: at the end mpv sends no END_FILE; it sets pause=yes, eof-reached=yes. The stall watchdog is off while paused too. v2 must watch `eof-reached`.
- Stop does not clear the stream URL, so by code reading the stall watchdog reopens a stopped stream after about 25 s.

### Status pills, top centre (5348-5399)
- "Stream lost - press play to retry"; "Reconnecting (n/5)..."; "Connecting stream..."; "Buffering N%"; "<name> is buffering..."; "N viewers are buffering...".

## 6. Subtitles (`DrawSubsPanel` P 1470-1770, `applySubtitleStyle` 2280-2314)

- "Subtitles enabled" (`sub-visibility`), "Open subtitle file...".
- Track list Off / Auto / "<title> (<lang>)", numbered when both are missing (P 1545-1561). The current choice "Auto" is never shown as such because `sid` is read as a number.
- Also a track popup on the bottom bar (4360).
- Panel remembers being open (`showSubs`).

| Setting | Range (default) | mpv | State |
|---|---|---|---|
| Delay | -10..10 s, step 0.1 (0) | sub-delay | works, saved |
| Size | 12-72 (36) | sub-font-size | works |
| Colour | RGB (white) | sub-color `#RRGGBB` | works |
| Opacity | 0-1 (1) | sub-opacity | **[broken, tested]** property does not exist; use `sub-color #AARRGGBB` |
| Bold, Italic | off | sub-bold, sub-italic | works |
| Outline | 0-8 (2.0) | sub-border-size | works |
| Position | 0-100 (90) | sub-pos | works |
| Font | config only (""= sans-serif) | sub-font | no UI, though the README mentions it |
| Shadow | config only (1.0) | sub-shadow-offset | no UI |
| Spacing | config only (0) | sub-spacing | no UI |
| Margins X / Y | config only (0) | sub-margin-x / -y | **[broken, tested]** sent as double, needs int64 |
| Align X / Y | config only (1 / 2) | sub-align-x / -y | **[broken, tested]** sent as int, needs "left/center/right", "top/center/bottom" |

- Live preview "The quick brown fox jumps" (P 1706-1743); "Reset style" (P 1745).

### OpenSubtitles (`media/opensubtitles.cpp`, UI P 1570-1700)
- User's own API key (masked); link "Get a free key from opensubtitles.com" → https://www.opensubtitles.com/consumers. Languages default "en", tooltip "Comma-separated codes, e.g. en,fa".
- "Search Online": "API key required" / "Load a video first" when missing.
- Request to `api.opensubtitles.com/api/v1/subtitles` with moviehash (size + first and last 64 KiB) and the file name, languages, most downloaded first, up to 25 results. User-Agent "SyncPlay v1". Timeouts 8 / 8 / 8 / 15 s, 16 MB cap. Follows the proxy setting.
- Results: Lang, Release, Download. Saved to `%TEMP%\SyncPlay-subs` with a sanitised name, then selected: "Subtitles loaded" [2s] (P 1643). Works only while the panel is open.
- Messages: "Searching...", "N subtitles found", "No subtitles found", "Invalid API key (check Settings)", "Search failed (HTTP n)", "Unexpected response from OpenSubtitles", "Downloading...", "Downloaded <name>", the server's message or "Download refused", "Download failed (HTTP n)", "Could not write subtitle file".

## 7. Audio, video, settings

### Audio
- Track popup Off / Auto / tracks (4408).
- Volume slider 0-100 with a % bubble while dragging; mute button (4236-4354). Disabled without media.
- Settings > Audio (P 305-369): Device "Automatic" + mpv's list, "Audio output changed" [1.5s]; "Refresh devices", "Audio devices refreshed" [1.2s]; "Audio delay (s)" -2..2. Neither is saved.
- Also there: Voice volume 0-100, "Voice: <state>" with "- microphone muted" / "- microphone live", "Enable voice in the Call panel before connecting.", "Voice is available once exactly one peer is connected."
- No volume boost, normaliser, equaliser or channel control.

### Video (Settings > Video, P 371-447)
- Brightness, contrast, saturation, gamma, hue -100..100 (0): **[broken, tested]**. The properties are accepted but the software renderer ignores them; pixels do not change. They will work in v2, so values users already saved will suddenly apply. Consider resetting them on migration.
- "Tone mapping": Auto, Clip, Linear, Gamma, Reinhard, Hable, Mobius, BT.2390. "Param" 0-1 (0).
- "Target peak (nits)" 100-2000 (300): **[broken, tested]** sent as double, needs int64. mpv stays on auto.
- "Add Shader", "Clear Shaders", "Remove": "Shader added", "Shaders cleared", "Shader removed" [1.5s]. **[broken, tested]** Clearing fails ("invalid parameter"; the operation is `clr` with an empty argument), so shaders stay and are appended again at every apply.
- Aspect: section 5. No zoom, pan, rotate, deinterlace or decoder choice.

### Settings panel (`DrawSettingsPanel` P 255-607)
- Tabs: Audio, Video, Appearance, Connection, Diagnostics, About. Each slider row shows a reset button when it differs from the default (P 202-246).
- **Appearance** (P 450-470): "Accent colour"; "Dynamic accent (match video)" on, "Tints the interface with the video's dominant colour."; "Reset accent"; "Frosted glass (blur)" on, "Turn off to save CPU on lower-end systems."
- **Connection** (P 472-546): "Use system proxy" with "No system proxy is configured in Windows." / "Proxy: …" + "Applies to streams, sessions, and online search. Local connections stay direct." / "All connections are direct."; Nickname; Server URL; Session password (masked; the only place to set it); "Auto-promote host" (**[broken]**, never used); Interface "Auto (best)" or "name (ip)"; "Transport: host relay server. Voice uses the same relay; TURN/STUN is not used."
- **Diagnostics** (P 548-558): "Enable file logging", "Log file: …", "Keep this off unless debugging connection or media issues."
- **About** (P 560-598): Version; "Update available: X" + "Get it" → https://github.com/AMIRSRAD/SyncPlay/releases/latest; author; https://amirsrad.ir; copyright.
- The nickname box re-announces the name to peers on every keystroke; peers see leave / join toasts while you type. v2: commit on Enter or focus loss.

## 8. config.json

`%APPDATA%\SyncPlay\config.json` (`ui/app_state.cpp` 67-267). Saved when `dirty`, at most every 2 s (5496), and on exit. Written to `config.json.tmp`, then renamed. A value of the wrong type falls back to its default.

| Key | Type | Default | Range / notes |
|---|---|---|---|
| nickname | string | "" | 64 bytes |
| sessionPassword | string | "" | 64 bytes, **plain text** |
| joinCode | string | "" | last code joined |
| serverUrl | string | "" | 256 bytes; hosting overwrites it |
| preferredInterface | string | "" | "" = Auto |
| signalingPort | int | 49152 | <= 0 or invalid → default (older versions saved 0) |
| allowGuestControl | bool | true | |
| autoPromote | bool | false | unused |
| useSystemProxy | bool | false | |
| volume | number | 100 | clamped 0-100 |
| speed | number | 1.0 | applied if > 0 |
| accentColor | [3 numbers] | [.40,.58,.98] | |
| dynamicAccent | bool | true | |
| glassPanels | bool | true | |
| sidePanels | bool | false | chat as a sidebar |
| dockPanelW | number | 0 | 0 = automatic |
| chatPosX, chatPosY, chatSizeW, chatSizeH | number | 0 | 0 = automatic |
| showSubs | bool | false | |
| subsDocked | bool | true | legacy |
| subsPosX, subsPosY, subsSizeW, subsSizeH, subsDockedH | number | 0 | legacy |
| subtitlesEnabled | bool | true | |
| subtitleDelay | number | 0 | |
| subtitleFont | string | "" | no UI |
| subtitleFontSize | number | 36 | 12-72 |
| subtitleColor | [3 numbers] | [1,1,1] | |
| subtitleOpacity | number | 1 | |
| subtitleBorderSize | number | 2 | 0-8 |
| subtitleShadowOffset | number | 1 | no UI |
| subtitleSpacing | number | 0 | no UI |
| subtitlePos | number | 90 | 0-100 |
| subtitleMarginX, subtitleMarginY | number | 0 | no UI |
| subtitleAlignX, subtitleAlignY | int | 1, 2 | no UI |
| subtitleBold, subtitleItalic | bool | false | |
| subtitleTrack, audioTrack | int | 0 | unused |
| subtitleOffset | number | 0 | unused |
| openSubsApiKey | string | "" | **plain text** |
| openSubsLangs | string | "en" | |
| voiceEnabled | bool | false | |
| voiceVolume | number | 70 | 0-100 |
| voiceInputThreshold | number | 0 | 0-1, shown as 0-25 % |
| voiceCaptureDeviceIndex | int | -1 | -1 = default; an index, so it can point to another mic after devices change |
| videoBrightness, videoContrast, videoSaturation, videoGamma, videoHue | number | 0 | -100..100, see 7 |
| videoToneMapping | int | 0 | 0-7 |
| videoToneMappingParam | number | 0 | 0-1 |
| videoTargetPeak | number | 300 | 100-2000 |
| videoShaders | [string] | [] | paths |
| recentMedia | [object] | [] | {path, position, duration, lastWatched, title}, max 8 |
| fileLoggingEnabled | bool | false | |
| openWithRegistered | bool | false | |
| openWithExePath | string | "" | |

Not saved: microphone mute (always starts muted), audio device, audio delay, aspect, window size and position, which panel was open (except subtitles).

## 9. Sessions

### Panel (`DrawSessionPanel` P 609-977)
Not in a session:
- "Host a party" / "Start a room on this PC"; "Join a party" / "Enter a code from a friend".
- Host: Port (49152), "Allow guest control" (read when the session starts; can be changed only while idle). Join: Server URL, Code (typed as capitals, Enter joins).
- Both: "Enable voice"; "Voice uses the host relay server. Microphone starts muted."; "Create Session" / "Join Session".

In a session (P 658-862):
- Heading: "Reconnecting...", "Connected - N watching", "Connected to host", "Waiting for guests...", "Waiting for host...".
- Avatars: yours (colour from your name), then plain H / G circles, max 8. A guest sees only the host, never other guests.
- Code in spaced letters, click to copy: "Click to copy the session code", "Session code copied".
- "Copy LAN link" → "LAN invite link copied" / "No session link"; "Copy URL" → "Server URL copied"; "Disconnect".
- Host: "Copy internet link" / "Preparing internet link..."; tooltip "For friends outside your network.\nAsks your router to open the port while you host."
- Details: "URL: …", "File: …", "Playback sync: …", "Estimated drift: 0.12s" (guest, > 0.01 s).

### Internet link (2054-2100, 2706-2730; messages P 814-836)
- Only on request, only while hosting: "Host a session first" [2.5s]; "Preparing your internet link..." [3s].
- Results: "Internet link copied" [2.5s]; "Link copied, but friends may not reach you - see the Session panel" [6s]; "Could not find your internet address" [4s].
- "Your router opened port %d for this session."
- "Your router didn't open the port. If a VPN is on, turn it off and copy the link again. Otherwise forward TCP port %s to this PC in your router's settings, or connect with Tailscale."
- "Your internet provider shares your address with others, so friends can't connect directly. Connect with Tailscale instead."
- "Internet address unavailable".
- UPnP (`core/port_mapping.cpp`): 1.5 s discovery per LAN address, 1 h lease renewed every 20 min, permanent lease if the router refuses timed ones, next port (up to 5) on conflict 718, removed when hosting ends or the app exits. Private or carrier-NAT address on the router → the "shares your address" message.
- Address lookup (`core/public_ip.cpp`): router first, then api4.ipify.org, api.ipify.org, icanhazip.com, ifconfig.me/ip. Never automatic, never cached, never logged. IPv6 is bracketed in links.

### Hosting and joining (SS 270-371)
- Ports tried: the chosen one, 28252, 28253, 28254, any free one: "Port N is unavailable - using M". All fail: status "Host failed", "Could not start host server. Check port/firewall/interface."
- 6-character code from ABCDEFGHJKLMNPQRSTUVWXYZ23456789; the session password works as a second code; both ignore case.
- Joining or hosting leaves the current session first. Starting to host while a stream plays offers that stream to guests.
- Reconnects by itself: 1 → 10 s backoff, 12 s connect timeout. A deliberate disconnect is never shown as a failure.
- The server listens on 0.0.0.0 whatever interface is chosen; the choice only affects the link.

### Status and errors (`updateStatus` SS 1280)
- "Idle"; "Connecting" / "Connecting to server..."; "Joining" / "Joining session..."; "Hosting - Waiting" / "Waiting for guest..."; "Hosting - Connected"; "Waiting" / "Waiting for host..."; "Connected"; "Reconnecting" / "Connection lost. Reconnecting..."; "Disconnected" / "Could not reach server."; "Invalid server URL."; "Could not join" + the reason.
- Reasons, shown until the next attempt plus a [1.5s] toast (too short to read): "Could not reach the host. Check the address, or ask for a new link."; "That server address is not valid."; "The host started a new session. Ask for the new code or link."; "No session with that code. Check the code with the host."; "Too many wrong codes. Try again in 5 minutes."; "The host refused the connection."
- Events in chat as small chips and as [1.5s] toasts (1772-1806): "Connected", "Disconnected", "Connection failed", "Guest joined" / "left", "Host joined" / "left", "Files verified", "File mismatch", "Host file ready", "Voice started" / "failed" / "ended". With names ("<name> joined") only the toast is shown.

### Guest control
- Guest actions: play, pause, seek, seek_delta, speed (0.25-4). The host applies them if "Allow guest control" is on and it has media: "Play", "Pause", "Speed 1.25x" (`applyControlIntent` SS 1335).
- After a guest's seek, its player may jump at once for 1.5 s instead of drifting.

### Sync engine (SS 409-860, SM)
- Host state every 1.5 s playing, 5 s paused, and at once on local actions and when a guest joins; not when nothing is loaded and paused.
- Drift: ≤ 0.05 s nothing; up to 1.0 s speed change of at most ±3 %, smoothed .6 / .4; ≥ 1.0 s seek. Paused, or right after a seek request: seek if off by > 0.05 s.
- Latency: host one-way + guest half round trip, clamped to 1 s, × speed, only while playing.
- Confidence text: "Sync idle", "Waiting for peer", "Sync host", "Waiting for sync", "Peer paused", "Synced" (< 0.12 s), "Drifting 0.32s" (< 0.75 s), "Resyncing 1.20s".
- Stop while playing keeps the host's `pause` flag off, so the host keeps broadcasting 0:00 "playing" every 1.5 s and pulls guests to the start (`isPlaying` 771, SS 435; pause flag **[tested]**, broadcast from reading). v2: "playing" must also require loaded media.

### File check (SS 1372)
- "Local file not loaded", "Host file ready", "Waiting for peer file info", "Files match", "File mismatch". Compares size, SHA-1 of the first 2 MiB and duration (0.5 s). Information only; never blocks sync. Streams match by URL.

### Shared streams (5101-5145)
- "Watch together", "The host wants to watch this stream:", the URL, "Open stream" / "Ignore". Late joiners get it too. Not asked again for the same URL, nor when already playing it. Cleared when the session ends.

### Buffering
- Both sides report buffering. Others see the pills in section 5. Cleared when that peer leaves.

### Compatibility
- The Android app speaks the same protocol. v2 must keep every 1.3.2 message and field (`docs/05-signaling-protocol.md`).

## 10. Voice

- Runs over the relay: s16 48 kHz mono, uncompressed, not encrypted. One call = host + exactly one guest; a second guest ends it (SS 567).
- Panel (`DrawCallPanel` P 1259-1468): "Voice Call", "Call: …", "Session: …", "Transport: host relay server"; "Enable voice for this session" (off ends the call and mutes the microphone); "Voice becomes connectable after exactly one peer is connected."
- "Microphone muted" (every start); Microphone list "Default microphone" + Refresh; changing it mid-call restarts capture.
- Mic threshold 0-25 %: "Threshold is a noise gate. 0% sends all mic input." Mic level meter, red over .85, with a mark at the threshold; works while muted. "Meter is live during a voice call."
- Voice volume 0-100 (70). "Connect Voice" / "End Call" / "Open Session". Hints "Enable voice here before connecting.", "Waiting for one connected peer.", "Voice is connected."
- An incoming call is accepted by itself if voice is enabled.
- Bottom-bar microphone button (4194-4228): "Enable voice in Call" / "Unmute microphone" / "Mute microphone"; if voice is off it opens the panel with "Enable voice in Call first" [1.5s].
- No echo cancellation, noise suppression, push-to-talk or speaking indicator.

## 11. Chat (`DrawChatPanel` P 1772-2896)

### Layout
- Two modes: floating window (drag and resize, saved) or full-height sidebar that shrinks the video (width drag, saved). Header buttons: Files and transfers, Chat overlay / sidebar, Emoji, Share File.
- Input stays focused after sending and is focused on opening. Placeholder "Type a message...". Limit 255 bytes of UTF-8 (about 63 emoji, 127 Persian letters).
- Empty state "No messages yet" / "Say hi to your watch party". Your default name in your own window is "You", for others "Guest".

### Messages
- Yours right, others left, at most 70 % wide. Consecutive messages of one sender are grouped: avatar and name on the first, time on the last or on hover.
- Dividers at the top, after 15 min of silence and at midnight: "Today HH:MM", "Yesterday HH:MM", "Mar 3, HH:MM" (P 2214-2245, `ChatDayLabel` P 121).
- "new" divider before the first unread message; never before your own.
- Sticks to the bottom only when already there; otherwise "N new message(s)" / "99+ new messages" jumps down.
- New messages slide in over .22 s; history does not animate (P 2183).
- Status text only for a failed message. Max 200 messages, in memory only (P 1886, 2800).
- Full Unicode with colour emoji and right-to-left text (DirectWrite, 257-420). Persian font order: Vazirmatn, Vazir, IRANSans, IRANYekan, Sahel, Shabnam, Dubai, Tahoma, Segoe UI.

### Links and times (`ScanChatInline` P 42)
- Up to 2 links per message; trailing `.,)]!?` cut off; longer than 10 characters; never `syncplay://`. "Open link" opens the browser (tooltip: full URL).
- "Stream" ("Watch this together") for .mp4 .mkv .webm .avi .mov .m3u8 .mpd .ts .mp3 .flac and youtube.com, youtu.be, vimeo.com, twitch.tv, dailymotion.com, soundcloud.com, streamable.com, bitchute.com, odysee.com (`LooksLikeMediaUrl` P 148).
- Up to 3 times per message (m:ss or h:mm:ss) become chips: "Jump everyone here".

### Emoji and reactions
- Picker, 8 per row, adds at the end of the text and closes: 😀 😂 😅 😉 😍 😲 😴 😷 😢 😭 😤 😡 😎 😱 😹 👍 (P 203-208, 2820).
- Reactions over the video: ❤️ 😂 🔥 👍 😮 😢 (4028). One per 0.25 s; at most 24 floating for 2.6 s (3200).

### Attention
- Taskbar button flashes for a chat message while another window is in front (1717-1723). No sound, no notification.

## 12. File sharing

- "Share File" picks any file up to 2 GiB; empty files refused; needs someone connected: "Nobody is here to receive this file yet".
- Receiver must accept (5147-5198): "Save this file?", "<sender> is sending you:", the name, "<size>  -  saved to your Downloads folder", "Save" / "Decline" ("File declined"). Shown only when no URL or invite prompt is open; max 8 waiting.
- Cards in chat: "Shared file", "Receiving file", "Received file", "File share failed", with progress and state (sending, receiving, sent, failed, received). Double-click a received file: "Double-click to open folder" selects it in Explorer.
- Files view (P 1920-2027): "Transfers: %d active, %d failed", "No file transfers yet.", File / Progress / State / Action, "Retry" for failed outgoing, "Folder", "Recently downloaded", "No downloaded files yet."
- Received into `%TEMP%\SyncPlay-incoming` under a random name, SHA-1 checked, then moved to Downloads as "name (1).ext" if taken. Abandoned parts older than 48 h are deleted at start. A stalled transfer fails after 90 s.
- 32 KiB chunks, paced: waits when 64 KB are unsent or the server has over 1 MB queued.

## 13. First run

- Name prompt when no nickname is set (4854-4929): "Welcome to SyncPlay", "What should we call you?", "Shown to others in chat and watch-party sessions.", hint "Your name", filled with the Windows user name, "Save" → "Hi, <name>" [2.5s] / "Skip" (asks again next start).

## 14. Toasts (5401-5472)

- Top left, stacked, .30 s in and out. Colour from the text: red for fail / Invalid / error / refused / Could not; green for Loaded / Added / Queued / Resumed / Downloaded / copied / cleared / Update available; accent otherwise.
- They expire in order: a long one in front keeps later ones on screen after their time.
- Session engine texts all get [1.5s] (1784).

## 15. Windows integration and support

- Taskbar (PL 146-294, 2744): Previous, Play / Pause, Next buttons; progress green / yellow (paused) / none; updated at most every 250 ms. The button shows the action it will do.
- Crash dumps `%APPDATA%\SyncPlay\crash-YYYYMMDD-HHMMSS.dmp` (`core/crash_dump.cpp`), normal + data segments + handles. Never offered to the user.
- Log `%APPDATA%\SyncPlay\syncplay.log`, off by default, moved to `syncplay.old.log` above 10 MB at start (`core/logging.h` 63).
- Update check (`core/update_check.cpp`): once per start in the background, GitHub latest release, drafts and pre-releases skipped, three-part version compare, follows the proxy. Only tells: "Update available: X" [5s] and the About tab. Does not download.
- Proxy (`core/net_proxy.cpp`): Windows' proxy, https entry, then http, then untagged. Switching applies live to mpv, sessions and web requests. Loopback always direct.
- Exit (5505-5545): save config, remove router mapping (max 2 s), stop rendering, close mpv (saves position), release the drop target.

### Installer (`packaging/SyncPlay.iss`, `build_installer.ps1`)
- AppId `{8B5D2C1A-4F3E-4A9B-9C7D-1E2F3A4B5C6D}` must stay the same or v2 installs beside v1. Program Files\SyncPlay, x64, administrator, LZMA2 max, English.
- Desktop icon optional (off); Start menu entry and uninstaller; "Launch SyncPlay" at the end (not in silent mode).
- Ships all DLLs, `assets`, app-local VC++ runtime and `tools\yt-dlp.exe` (refreshed if older than 14 days, because old yt-dlp stops working).
- Does not check for a running SyncPlay. The exe has no version information (SyncPlay.rc has only the icon).
- Uninstall leaves behind: `%APPDATA%\SyncPlay`, `SyncPlay.Video`, `Applications\SyncPlay.exe`, the OpenWithProgids entries and the HKCU `syncplay` key.
- `scripts/register_file_associations.ps1`: same open-with entries, by hand.
- Release build uses the baseline x86_64 libmpv, not the v3 (AVX2) one, so older CPUs work (`release.yml`).

---

## Traps: behaviour that was fixed once and must stay fixed

### Playback and streams
1. **Broadcast a seek when it lands, not when it is asked for** (PLAYBACK_RESTART, 2562-2577). mpv reports the old position until then; a paused host then sent the wrong time and never corrected it. Ignore the event while `seeking` is still true.
2. **Suppress host state while a stream opens or reloads** (2410-2414). mpv reports 0:00 meanwhile; sending it threw every guest to the start.
3. **A reloaded stream first lands on 0:00.** Keep `streamResumeTarget` until time-pos is at least half the target, with a 10 s deadline (2562, 2653).
4. **Never seek a live stream on reload** (2578). Rejoin the live edge.
5. **Reconnect without re-sharing the URL** (1932), or guests are asked to accept the same stream again on every hiccup.
6. **Refill the retry budget only when the position really moves** (1826), or a dead server is retried forever.
7. **Capture what you need before END_FILE**: properties may already be empty then (2537).
8. **`network-timeout` is needed**: without it a stalled read froze even play / pause.
9. **Cap page videos at 1080p**; above it, separate streams stuttered.
10. **Continue-watching checks `exists()` off the UI thread** (2896). One dead network share froze the interface for about 400 ms each time.
11. **Save the position every 5 s**, not only on exit, so crashes keep it (2755).
12. **Re-apply the subtitle style on every file load** (2583). The code gives no reason; keep it unless v2 proves it unnecessary.

### Sync
13. **A buffering guest must not seek to catch up.** Corrections flush its cache and it buffers forever. Record the state and do one catch-up seek when the cache is full again (SS 734, 804).
14. **Repeat the paused state every 5 s** (1.3.2). A guest that missed the pause otherwise plays on. Ignore a repeat already applied, because an inexact landing would seek forever.
15. **Never broadcast with nothing loaded.** After Stop the position is 0:00. v1 has this only when paused (section 9).
16. **Drop state with an old sequence number, and reset the counter when the host returns** (SS 804, 847), or a restarted host is ignored.
17. **Resync at once after a guest opens a shared stream or file** (2578, SS 760), extrapolated at most 120 s. Otherwise it stays at 0:00 beside a paused host.
18. **Correct small drift by speed, not seeks**, max ±3 %; back to exact speed once in sync.
19. **Late joiners get the stream again; nobody is asked twice** for the same one (122-131).

### Session and network
20. **Sending to a peer that just left throws** in the WebSocket library and crashed hosts (`network/safe_send.h`). Every send must be guarded.
21. **Probe that a port is really free** (`signaling_server.cpp` `portIsFree`). SO_REUSEADDR let two hosts share one port, and guests reached the wrong room.
22. **Fall back to other ports** (SS 300): Windows reserves random port blocks for Hyper-V / WSL, sometimes including 49152.
23. **Ignore events of old connections** (generation checks), or a late close kills the new session.
24. **Bind 0.0.0.0**, offer the private address, treat a vanished adapter as Auto.
25. **UPnP discovery must leave through the right adapter** (multicast), and the mapping must be removed when hosting ends; a new mapping must not race the removal.
26. **Never cache the public address**; it changes with a VPN.
27. **Codes ignore case and are guess-limited** (10 per address, 5 min), but never for people already inside.
28. **An empty room stays open** so the host can come back after a drop.
29. **Bound every value from a peer**: names 64 bytes, URLs 2048, reactions 16 bytes. Cut UTF-8 only between characters; replace invalid UTF-8 (throwing JSON output crashed); tolerate wrong JSON types.
30. **Do not queue reactions, buffering flags, pings or voice while offline.** A stale "buffering" sent after a reconnect stayed on every screen. Queue chat.
31. **Slow guests must not block sync or fill memory**: at most 64 KB of file data in flight per peer so state messages still get through; a sending guest is paused when 4 MB wait and resumes under 1 MB; past 256 MB that peer's copy of the transfer is given up, the peer stays (`signaling_server.cpp` 378-412, 644).
32. **Guests cannot send state, open_url or files as the host**; the host role needs the secret key.

### Files and chat
33. **Names from peers never become paths** (`sanitizeShareFileName` SS 80). Never pass a received path to ShellExecute (legacy `FILE|` messages, 1679).
34. **Moving from %TEMP% to Downloads may cross drives**, so a plain rename is not enough (MOVEFILE_COPY_ALLOWED, SS 1106).
35. **Paths and %APPDATA% are Unicode.** ANSI versions broke start-up for non-Latin user names and hashing of non-Latin file names (AS, 1873). Use the `error_code` forms: the throwing ones ended the app on an unreadable drive.
36. **Auto-scroll intent is remembered**, not measured after new text was added (P 2061-2084).
37. **Your own message is never "new"** (P 2204, 2805); it flashed the divider.
38. **Persian needs taller lines**, or descenders are cut (P 2032), and a real Persian font.
39. **Emoji are cropped, then centred and scaled to fit**; stretching the layout box pushed them off-centre (453, 4045).
40. **Show an offered file only when no other prompt is open** (5150).

### Window and system
41. **Show the window only after the first frame.** Slow start-up (cold disk, antivirus, driver) made Windows cover it with a white ghost window (1165-1170).
42. **Notify the shell about file types from a background thread** (732). It waits for other programs; a busy Explorer froze start-up.
43. **Do not resize the swap chain during a window drag** (PL 463-491).
44. **Hide the window while switching to and from fullscreen**, with DWM transitions off (PL 96-144). No reason is written down; presumably flicker.
45. **Keep controls while the pointer moves anywhere** (3388), not only over the bars; they vanished under a moving mouse.
46. **Invite links need consent** and a strictly checked URL: a link gives a stranger control over playback.
47. **Write config atomically** and at most every 2 s; a crash in the middle left an empty file.
48. **One failing background task must not take down the app** (`core/task_queue.h` 35).
49. **Voice queue trimmed to 80 ms** when it exceeds 250 ms; otherwise a hiccup leaves a permanent delay.
50. **A missing microphone falls back to the default one** instead of failing the call.

---

## Weak or missing in v1

1. The screen can go to sleep during a film: nothing keeps the display on.
2. The mouse cursor stays visible in fullscreen.
3. The picture sliders, Target peak, subtitle opacity, margins and alignment, and Clear Shaders do nothing (sections 6, 7).
4. Ctrl+O and S are advertised but missing; Alt+Enter probably never works.
5. No mouse wheel volume, click to pause, frame step, chapters, A-B loop, screenshots, timeline thumbnails or buffered range.
6. No shuffle, repeat, next file from the folder, saved playlists, or handling of the end of a file.
7. Subtitle files and folders cannot be dropped; only the first command-line file opens.
8. No quality choice, cookies or self-update for yt-dlp.
9. No volume boost or normaliser; audio device and delay are forgotten.
10. Window size and position are forgotten.
11. Stop is half-finished: a stream comes back after 25 s, and a playing host drags guests to 0:00.
12. A stream that ends early is not recovered when it is the only item.
13. The panel shows no names of who is watching, and guests do not see each other; "Auto-promote host" does nothing.
14. The session password can be set only in Settings and is stored in plain text, as is the OpenSubtitles key.
15. Session errors disappear from toasts after 1.5 s.
16. Voice: one guest only, uncompressed, no echo or noise reduction, no push-to-talk, microphone saved by index.
17. Chat: no history after closing, short messages, 16 emoji, no replies, no notification outside the taskbar.
18. Sessions are not encrypted, except where the user puts a wss server in front.
19. Online subtitle downloads attach only while the panel is open.
20. No lock-screen media controls (SMTC); the installer does not notice a running copy; the uninstaller leaves registry keys behind.
