# lxtaz-files changelog

## [Unreleased]

- Desktop right-click menu: "Take a Screenshot…" under "Desktop
  Background…", runs lxtaz-shot; shown only when lxtaz-shot is installed.
- The SliTaz wallpapers (`slitaz-dark.jpg`, `slitaz-light.jpg`) move
  from slitaz-configs to /usr/share/lxtaz/wallpapers, shipped by the
  lxtaz-wallpapers package (no dependencies, also needed by slitaz-configs).
- Default desktop on a fresh account: without files.conf or pcmanfm user
  settings, our wallpaper matching the GTK theme (dark with SliTaz-Dark,
  the default) instead of a plain gray background; no more pcmanfm.conf.
- The background dialog opens in /usr/share/lxtaz/wallpapers.
- The desktop watches files.conf and redraws when another program changes
  `[desktop]` (lxtaz-ctrl dark mode).
- Default terminal: the `terminal` wrapper (TazTerm) instead of sakura.
- Install the XDG autostart entry for `lxtaz-files --desktop`.
- Search entry: space between the magnifier icon and the text.

## 0.1 (October 2026)

- First version: header bar with path bar and location entry, places
  sidebar (local only), grid and list views, search filter, thumbnails,
  threaded copy/move/link/trash/delete with conflict dialog, hand-made
  drag and drop, clipboard compatible with pcmanfm, rename/new folder
  popover, properties, Open With, terminal here, French translation.
- Desktop mode (`--desktop`): wallpaper on every monitor and as root
  pixmap, ~/Desktop as a column grid in the work area, rubber band,
  keyboard, our own right-click menu, Desktop Background dialog,
  pcmanfm desktop settings imported on first run.
