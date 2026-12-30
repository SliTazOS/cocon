# CHANGELOG — cocon-mon

## 1.0 (2026-10-31, unreleased)

- Cards: text and borders follow the text color of the theme
  (`currentColor`), not `fg_color`, which not every GTK 3 theme defines:
  without it the text was white, also on a light theme.
- Memory: used RAM counted as free(1) does (total - free - buffers -
  cache), not total - MemAvailable, which showed 2 GiB where free said
  1.4 GiB.
- LXTaz is now **Cocon**: lxtaz-mon becomes cocon-mon (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- New tool: GTK3 system monitor, cards with 60 s graphs for processor,
  memory, network and disks in a 2x2 grid, read from /proc and /sys
  (no libgtop). The process list is a second page (Processes button,
  Esc back), scanned only while it shows.
- Process list grouped by application: menu name and icon from the
  .desktop files, helpers of a browser on the same row, kernel threads
  folded by base name.
- Search, All processes toggle, End Process with confirmation (whole
  group or one process).
- Own icon in the lxtaz line (load gauge on the dark tile), menu
  entry, French translation.
