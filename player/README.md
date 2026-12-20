# cocon-player

Light **media player** for the Cocon desktop: video and sound files, one
window, a control bar. Part of the [cocon](../README.md) monorepo. GTK3,
works under Xorg and Wayland.

Made for the core ISO: it decodes with **ffmpeg-lite** (FFmpeg built
without encoders, filters, devices or network: about 7 MB installed,
2 MB on the ISO, in its own `/usr/lib/ffmpeg-lite`) and plays the sound
through **ALSA**. No SDL, no gstreamer, no pulseaudio. The full `mpv`
route would add 43 MB installed, 12 MB on the ISO.

```
player/                  <- this tool (package + binary: cocon-player)
├── src/
│   ├── cocon-player.c   <- the whole program (C, gtk+3, alsa, ffmpeg-lite)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo): fr, tr
├── data/
│   ├── cocon-player.desktop  <- menu entry (Sound & Video), MIME types
│   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/cocon-player.{svg,png}
└── CHANGELOG.md
```

## Build

```sh
sudo tazpkg get-install gtk+3-dev alsa-lib-dev ffmpeg-lite-dev pkg-config gettext-tools
cd src && make
cd ../po && make
```

The Makefile reads the FFmpeg flags from `FFMPEG_PC`
(`/usr/lib/ffmpeg-lite/pkgconfig`), so a full `ffmpeg-dev` installed
next to it is never used. The rpath to the private libdir comes with
the `.pc` files.

Runtime deps: `gtk+3`, `alsa-lib`, `ffmpeg-lite`.

## Use

```sh
cocon-player                  # empty window: open or drop a file
cocon-player movie.mkv        # play a file
cocon-player *.mp3            # play the files one after the other
cocon-player ~/Music/Album    # a folder: its sound and video files, by name
cocon-player mix.m3u          # a playlist (.m3u, .m3u8)
cocon-player                  # video view, the last list behind the list button
cocon-player --audio          # music view on the last list
```

| Key | Action |
|-----|--------|
| Space, K, click on the video | play / pause |
| Left / Right | back / forward 10 s |
| Home | back to the start |
| Up / Down, mouse wheel (video or volume icon) | volume |
| Middle click on the volume icon | mute |
| M | mute |
| F, F11, double click | fullscreen (controls and cursor hide after 2 s), videos only |
| Escape | leave fullscreen |
| Page Up / Page Down | previous / next file |
| L, loop button | loop: off, all files, this file |
| P, list button | show / hide the playlist (music: the mini player) |
| Delete | remove the selected file from the playlist |
| Ctrl+O | open files |
| Ctrl+S | save the playlist (.m3u) |
| F1, Ctrl+? | keyboard shortcuts window |
| Q, Ctrl+Q, Ctrl+W | quit |

Window: a GTK header bar like Cocon Files: Open on the left, the
playlist button and the menu on the right (open files, save and clear
the playlist, loop mode, keyboard shortcuts, about). The control bar at
the bottom keeps playback only: play, time, seek bar, loop, volume,
fullscreen.

Two layouts. A video plays in the black area, the playlist is a panel on
its right. A sound file shows the **music layout**: a header with the
cover (else the player icon), title, artist and album, the playlist at
full width below; P folds the list away and leaves a **mini player**
(header and controls). The layout follows the file playing. Started
without files, the player always opens on the video view; while nothing
plays, the list button switches between the video view and the music
view (`--audio` starts on the music view).

Playlist: the list shows the files, the one playing in
bold. Double click plays a file, drag moves it, Delete removes it. It
opens by itself for several sound files, stays closed for a video, and
follows the P key once used. Ctrl+O and files dropped on the window are
added to the end of the list (dropped on the list: where they fall); a
new list from the command line or Cocon Files replaces it. The menu
saves it as an `.m3u` (in `~/Music/Playlists` when that
folder exists, else `~/Music`; files under the playlist's folder are
written relative to it, so a list next to the music still works from a
USB key) and clears it. An `.m3u` / `.m3u8` opens like a
folder: relative paths, `file://` URIs and Latin-1 lists are read,
network URLs are skipped.

Started without files, the player loads the last list, the file that
was playing ready: Space or the play button plays it, the list button
shows it. Files gone since are left out.

The volume and the loop mode are kept in `~/.config/cocon/player.conf`
(`[player] volume`, `loop` = `off`, `list` or `file`, and `current`,
the file of the last list), the last list in `~/.config/cocon/player.m3u`.

## What it plays

The formats are those of the `ffmpeg-lite` receipt (wok):

- video: H.264, HEVC, VP8, VP9, MPEG-1/2/4, MS-MPEG4 v3, Theora, MJPEG
- sound: AAC, MP3, MP2, Vorbis, Opus, FLAC, AC-3, E-AC-3, PCM
- files: MP4/MOV, MKV/WebM, AVI, MPEG-TS/PS, Ogg, FLV, WAV, MP3, AAC, FLAC

No AV1 (needs dav1d), no network streams, no hardware decoding: an old
32-bit machine plays SD video, not 1080p. Subtitles are not shown yet.

## How it works

Three threads per file. The **demuxer** reads packets into one queue per
stream; each seek bumps a serial number and anything older is dropped.
The **video** thread decodes and scales each frame straight to the size
on screen (swscale to BGRA, the cairo RGB24 layout) into a 4-slot frame
queue. The **audio** thread decodes, resamples to 48 kHz stereo and
writes to ALSA; after each write it sets the master clock from the
written timestamp minus the ALSA delay. A 5 ms GTK timer shows the frame
due at the clock and drops late ones. Without a sound device the clock
runs on its own and the video still plays.

Debug: `COCON_PLAYER_DEBUG=1` prints the streams, seeks and, each
second, the clock with the frames shown and dropped and the lowest
level of the ALSA buffer (`alsa min`). A sound gap leaves one of these
lines at its time:

| Line | Meaning |
|------|---------|
| `late at T: alsa holds N ms, M ms since the last write (W ms waiting for a packet)` | the player fed ALSA too late: the file was read too slowly when W is close to M, else the decoder or a busy machine |
| `alsa write took M ms, holds N ms after it` | N near 0: the player was woken up too late (busy machine); N high: the sound device stopped playing for M ms |
| `alsa Broken pipe` | the buffer ran empty (underrun) |
| `read M ms` | a read of the file took more than 100 ms |

A gap without any line is not in the player: the sound server, the
driver or the file itself. A pause can leave a `late` line.
`COCON_PLAYER_DEVICE=<alsa pcm>` picks another ALSA device than
`default`.
