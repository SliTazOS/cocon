# CHANGELOG — cocon-player

## Unreleased (2026-11-26)

- LXTaz is now **Cocon**: lxtaz-player becomes cocon-player (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Sound gaps through PulseAudio (forum report): the ALSA buffer goes from
  150 to 400 ms, `COCON_PLAYER_LATENCY` (ms) to try another size. The
  clock still subtracts what ALSA holds, so A/V sync does not move;
  pause and seek drop the buffer as before. A volume change is heard up
  to 0.4 s later.
- Debug, to find who is late when a sound gap is heard: a `late` line
  when a write reaches a nearly empty ALSA buffer (time since the last
  write, time spent waiting for a packet) and an `alsa write took` line
  when a write blocks longer than the buffer lasts or leaves it nearly
  empty (README, Debug).
- Debug: the ALSA device, buffer and period at open, and in the line
  printed every second the lowest delay ALSA held before a write
  (`alsa min`), near 0 when the player feeds the sound too late.
- JPEG covers and MJPEG videos go to swscale as YUV with full range
  instead of the deprecated YUVJ formats (same pixels, no more
  "deprecated pixel format used" warning in debug).
- Loop (user request): a button in the control bar and the L key go
  through off, all files (back to the first file after the last one,
  Page Up / Page Down wrap around) and this file (the same file again,
  the window keeps its size). Off is the button dimmed. Saved in
  player.conf (`loop`). A seek clears the end of file flag at once, so
  the end is not seen twice while the demuxer seeks.
- Playlist panel (list button, P key): the files of the list, the one
  playing in bold with a play icon; double click plays, drag reorders,
  Delete removes (the one playing goes on with the next). Opens by itself
  for several sound files, closed for a video, the user's choice wins
  once made; hidden in fullscreen. The window grows by the panel; without
  a video it takes the sound size, and an empty window gets its size
  back when the panel closes.
- Ctrl+O and drag and drop add to the list instead of replacing it (at
  the drop point on the list); an ended or empty player starts the first
  added file. A folder (command line, drop) gives its sound and video
  files sorted by name, not recursive.
- Playlists: `.m3u` / `.m3u8` open like a folder (command line, Ctrl+O,
  drop, LXTaz Files: new MIME types); relative paths, `file://` URIs,
  BOM, CRLF and Latin-1 lists read, network URLs and nested lists
  skipped. Save button under the list and Ctrl+S: `~/Music/Playlists`
  when it exists, else `~/Music`, named after the list's .m3u or the
  first file's folder; paths under the playlist folder written relative.
  A clear button empties the list.
- The last list comes back when the player starts without files
  (`~/.config/lxtaz/player.m3u`, the current file in player.conf): the
  file that was playing is ready, Space or play starts it;
  files gone since are left out.
- Music layout: a sound file shows a header (cover at 96 px, else the
  player icon; title, artist, album; a click plays or pauses) over the
  list at full width, no black video area and no fullscreen, 480x460.
  The list button and P fold the list away: a mini player (header and
  control bar). The window is sized when the layout changes, not at each
  song. Videos keep the video area with the list on the right.
  Started without files, the player always opens on the video view, the
  last list loaded behind it; while nothing plays, the list button
  switches between the video and music views. `--audio` starts on the
  music view. Emptying the list keeps the music view.
- GTK header bar like LXTaz Files: Open on the left, the playlist
  button (pressed while the list shows) and a menu on the right: open
  files, save and clear the playlist (out of the list's footer, gone),
  loop mode as radio items in step with the button and L, keyboard
  shortcuts, about. The control bar keeps playback only.
- Keyboard shortcuts window (F1, Ctrl+?, menu): GTK's own, in three
  groups (playback, playlist, window), searchable.
- About dialog, version 1.1.
- Time and seek bar back to zero when nothing is open (they kept the
  last file's after the list ended or was emptied).

## 1.0 (2026-11-22, unreleased)

- New tool: light GTK3 media player for video and sound files, built on
  the decode-only FFmpeg of `ffmpeg-lite` and ALSA, so it fits the core
  ISO (about 2 MB with its libraries).
- Audio clock drives the video; frames are scaled once to the window
  size by swscale and late ones are dropped. Without sound device the
  video still plays.
- Control bar: play/pause, time, seek bar, volume, fullscreen, open.
  Fullscreen hides the controls and the cursor after 2 s.
- Sound files show their cover (JPEG) with title and artist.
- Smooth seek bar (moved on every display frame, left alone while
  dragged).
- Keyboard shortcuts, mouse wheel volume (on the video or the volume
  icon), middle click on the volume icon mutes, click on the video
  pauses (web player habit), double click fullscreen, click on the empty
  window opens a file,
  drag and drop, several files played in a row, volume saved.
- Keeps the screen awake while a video plays (session inhibit, X screen
  saver reset).
- Own icon in the lxtaz line (white play triangle in an orange disc),
  menu entry with MIME types, French and
  Turkish translations.
