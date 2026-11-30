# CHANGELOG — cocon-shot

## 1.0 (2026-10-21, unreleased)

- LXTaz is now **Cocon**: lxtaz-shot becomes cocon-shot (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- New tool: GTK3 screenshot of the whole screen, the active window (with
  its frame) or a mouse-picked area, optional delay.
- Preview window: save (PNG/JPEG, editable name and folder), copy to the
  clipboard, open with an app, retake.
- Options window: delay, then three big Screen / Window / Area buttons
  that capture on click (last mode focused, Enter repeats it). No
  GtkDialog or GSettings warnings on stderr.
- Script mode: `-o FILE` and `-c` skip the preview.
- Own icon in the lxtaz line (camera on the dark tile), menu entry,
  French translation.
- Openbox `Print`, `Alt+Print` and `Shift+Print` run `lxtaz-shot -f`,
  `-w` and `-a` (slitaz-configs r362), `mtpaint -s` where it is absent.
