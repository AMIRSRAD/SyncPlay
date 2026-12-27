# 02 — Media & Render Pipeline

## The pipeline

```text
 file / link / host's film
        |
      libmpv        reads, decodes on the graphics card, plays the sound
        |           (vo=libmpv, render API "d3d11", renderer gpu-next)
        v
   FilmTexture      an RGBA8 texture on Qt's own Direct3D 11 device
      /    \
 FilmNode   Backdrop      the film in the window; the same picture, small and blurred, for glass
      \    /
   Qt Quick scene   controls, chat, subtitles menu ...
        |
      window
```

mpv draws straight into a texture that Qt's scene graph uses. A frame never passes through main
memory. This needs one Direct3D 11 device for both, so `main.cpp` forces Qt to Direct3D 11 and no other
backend can work.

Subtitles are drawn by mpv as part of the film.

## Who does what

| Class | Thread | Job |
|---|---|---|
| `MpvPlayer` (QML: `Player`) | GUI | owns mpv, all commands and properties. Never blocks: everything is asynchronous |
| `VideoItem` | GUI | the QML item: size, place, attaching to a window |
| `FilmNode` | render | its `preprocess()` draws the film just before the scene is drawn |
| `VideoSurface` | both | mpv's render context, waking, captures |
| `SeekPreview` | its own | the pictures on the timeline, with a second mpv |

`MpvPlayer` is spread over `PlayerStreams.cpp`, `PlayerQuality.cpp`, `PlayerSettings.cpp`,
`PlayerTracks.cpp` and `PlayerUtil.cpp`. `PlayerPrivate.h` holds the shared state, including
`FilmClock`: mpv reports positions in steps of a frame, and the clock moves evenly between them.

## Drawing a frame

1. mpv says on one of its threads that a frame is ready (`wake()`).
2. The surface asks for the frame in one of three ways (`Mode`):
   - *Direct*: the render thread is woken without the GUI thread, so a busy interface cannot make the
     film stutter.
   - *Gui*: through the GUI thread, where the direct way is not possible.
   - *Hidden*: the window is minimised or covered. Frames are taken but not drawn. Without that mpv
     would wait 0.2 s for each of them and fall behind the sound.
3. mpv draws into `FilmTexture`. The texture object stays the same when the size changes, so shaders
   that use it never hold a dead pointer.
4. Qt draws the scene with it.

**When the film changes its size.** With many films mpv compiles a new shader for every size the picture has
not had before. That takes up to half a second, and the render thread stands still meanwhile. Therefore:

- While the chat slides in or out, mpv goes on drawing at the old size and `VideoItem` only scales the picture
  (`sliding`). It is drawn at the new size once, at the end.
- In a room, the sizes that one click can bring (with and without the chat, in the window and in full screen,
  `sizesToCome` in `Main.qml`) are drawn once, unseen, with the first picture of a film
  (`VideoSurface::rehearse`). While a film plays, only the likeliest is made ready; the others wait for a pause.
- mpv keeps the compiled shaders in `shader-cache`, so all this costs a few milliseconds the next time.

Rules that keep two renderers on one device apart:

- The device is made thread-safe (`SetMultithreadProtected`) at once. mpv does that itself only when its
  first decoder starts.
- The device state is cleared before and after calls to mpv. Each side assumes nothing about the other.
- All `mpv_render_*` calls are behind one lock, since mpv allows one at a time.
- The renderer is `gpu-next`. If a graphics card cannot do that, mpv's older renderer is used.
- mpv must end while Qt's renderer still exists. `main.cpp` keeps that order.

**Captures.** Moments sent to the chat, the pictures of "Keep watching" and the colour of the film (a
tiny picture once a second, only if something is tinted with it) are scaled down on the graphics card
and fetched a few frames later, without waiting. "Save this picture" uses mpv's own screenshot; for HDR
films it saves what the screen shows.

## Glass

`Backdrop` (`src/ui/`) keeps the film, or the picture on the start page, at 1/8 size and blurs it on the
graphics card. Every glass panel samples that one texture (`qml/shaders/glass.frag`). All steps are
recorded in the frame that shows the picture. A chain of layered effects would ask for a new window
update at every step, and turned 24 film frames a second into 150 redraws.

Beside the film, where the chat lies, the shader goes on with the blurred film as in a mirror, so the glow has no
visible edge.

Only the theme "Dark glass" shows glass over a film that fills the window. The others put the film in a
frame (`FilmFrame.qml`, `frame.frag`).

## mpv set-up

Set in `MpvPlayer.cpp` before mpv starts. No user configuration, scripts or on-screen display of mpv are
loaded. The ones worth knowing:

| Option | Why |
|---|---|
| `keep-open=always` | every end of a file stops there and `onEof()` decides: a broken stream, repeat, or the next film |
| `video-sync=audio` | matching the screen's rate would change the speed by up to 1 % and fight with the sync corrections |
| `video-timing-offset=0.012` | frames are due about one screen refresh early, the time they need to reach the screen |
| `allow-delayed-peak-detect=yes` | HDR brightness is taken from the last frame instead of waiting for this one |
| `network-timeout=30`, `reconnect...` | a dead connection must not block reading for ever |
| `audio-fallback-to-null=yes` | a sound card that is unplugged does not stop the film |
| `gpu-shader-cache-dir` | compiling shaders costs up to half a second the first time |
| `ytdl=yes` | libmpv has this off by default, unlike the mpv program |

Decoding on the graphics card is on by default and can be switched off (*Settings, Picture*).

**Picture quality.** "Automatic" picks one of three levels from the memory of the graphics card and
the size and frame rate of the film (`PlayerQuality.cpp`). Two seconds in a row with lost or slow frames
lower the level until the app is started again or the setting is changed. "Best picture" and "Save power" are the highest and the lowest
level.

**Speed.** `setSpeed` is also used by the sync corrections. The interface shows the round value that
people chose and not the correction (`shownSpeed()`).

**Delays.** Sound and subtitle delays belong to one film. The last 300 films that needed any are kept
(`FilmDelays`).

## Links

`Links.cpp` and `PlayerUtil.cpp` decide what a text is: a media link, a page link, an invite or a room
code.

- **Media links** (known file endings, HLS, DASH, `rtmp`, `rtsp`, `srt` and others) go straight to mpv.
- **Page links** go to yt-dlp through mpv's hook. The app looks for `yt-dlp.exe` in the data folder
  (`tools\`), beside the exe, in the data folder of 1.x and at last on `PATH`. The hook always gets a
  full path, because Windows would otherwise also look into the current folder.
- In a room the **page link** is shared, never the address yt-dlp found. Those expire and often work only
  for one computer.
- "Best" quality means what the main screen can show, at least 1080p. If this computer cannot keep
  up with it, SyncPlay says so and goes on in 1080p.

## Streams that break

A stream can fail in three ways (`PlayerStreams.cpp`):

- **A short drop.** ffmpeg opens the connection again by itself.
- **An error, or an end long before the end.** The link is loaded again at the last good position. Up to
  5 tries with 1, 2, 4, 8 and 10 s in between; 2 tries if it never opened at all.
- **Silence without an error.** When the position has not moved for 25 s while playing, the same happens.
  A page link gets four times as long to open.

After the last try the film stays open and play tries again. Only real progress gives new tries, so a
dead server is not asked for ever. **Live streams** are joined again at the live edge, never at the old
position.

While the host's stream is loading again, no `state` is sent. A player that is loading reports position
0, which would take every guest back to the start. See
[04, Stalls, reloads and buffering](04-sync-algorithm.md#stalls-reloads-and-buffering).

## The host's film

A guest without the film can play the host's file. mpv opens a link of our own, `syncplay-remote://`
(`RemoteStream.cpp`), and its reading thread asks `RemoteFile`:

- Guest (`network/remote_source.h`): pieces of 256 KB, several on their way at once, 32 MB read ahead,
  64 MB kept. A short drop of the connection waits instead of failing.
- Host (`network/range_server.*`): gives out only the file it is playing now, from a thread of its own.
  Guests are served in turns, and voice and chat go first.

Closing wakes every waiting read (`cancelRemoteStreams()`), so the app never hangs on a host that is
gone.

## Pictures on the timeline

`SeekPreview` runs a second mpv: its own graphics device at low priority, key frames only, no sound,
384 pixels wide. It starts with the first request and ends 12 s after the last one. Films watched without
touching the timeline pay nothing.

It is not used for page links, HLS, DASH and the host's film, and gives up on links that answer too slowly.
