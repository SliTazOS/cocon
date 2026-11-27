# CHANGELOG — lxtaz-player

## Unreleased (2026-11-26)

- Loop (user request): a button in the control bar and the L key go
  through off, all files (back to the first file after the last one,
  Page Up / Page Down wrap around) and this file (the same file again,
  the window keeps its size). Off is the button dimmed. Saved in
  player.conf (`loop`). A seek clears the end of file flag at once, so
  the end is not seen twice while the demuxer seeks.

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
