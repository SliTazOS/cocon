# cocon-files changelog

## [Unreleased]
- Desktop: repaint only the cells that change (hover, selection, a row
  update, the rubber band) instead of the whole screen, and keep the
  wallpaper's X pixmap off the desktop window's drawable: GTK expanded
  every repaint to the full window after that. A hover on a 1080p screen
  went from a full screen flush to about 9k pixels, which is what made the
  desktop flicker on big screens (bug 1134).
- Sidebar without gvfs-udisks2: the system partition is no longer offered
  as one more internal disk when the kernel mounts it as `/dev/root` and
  fstab has no line for `/`.
- Spanish translation (es).
- Sidebar: no second line along the window edge (the viewport around the
  places column was framed), visible since the themes pad CSD windows.
- No phantom drive: an fstab entry whose device does not exist (the live
  `/dev/cdrom` on a machine without an optical drive) is no longer shown
  in the sidebar.
- Autostart entry (`--desktop`): `X-Cocon-Respawn=true`, cocon-session
  restarts the desktop after a crash.
- LXTaz is now **Cocon**: lxtaz-files becomes cocon-files (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- USB drives without gvfs: a plugged key was never offered (GIO alone
  only knows what is mounted). The USB partitions now show in a section
  under the places, mounted or not, each keeping its row. A click mounts
  through `cocon-ctrl-helper mount` (cocon-su, no password for admins) in
  `/media/USER/LABEL` and opens it; a mounted drive opens, takes drops,
  is highlighted while browsed and has an eject button (`helper umount`).
  GIO's own row for that mount (its unmount is refused to a user) is
  filtered out of the GTK sidebar. The drives sit with Computer and the
  bookmarks come last (a second GtkPlacesSidebar, bookmarks only, under
  the drives). Off when gvfs-udisks2 is installed.
  gvfs, gvfs-udisks2, udisks2, polkit and libatasmart are no longer
  needed for removable drives.
- Compress… in the right-click menu: one archive of the selection, made
  in the current folder. A popover asks the name and the format (tar.gz
  and tar always with busybox; tar.xz, tar.bz2 and zip when `xz`,
  `bzip2`, `zip` are installed), the last format is remembered (`archive`
  in files.conf). Runs as an operation (progress row, cancel); the
  archive is written in a hidden folder and only shows up once complete.
- Sidebar edge (pankso): the theme drew a 16 px grip (separator margins
  plus GTK grip dots) and a border. Now one solid 4 px bar, the same as
  in Pli and TazTerm, no border.
- Extract: password protected zip files. unzip asked the password on a
  terminal there is none of ("unable to get password"); it now gets one
  with `-P`, empty first, and its exit 82 (no or wrong password) opens a
  password dialog, again until it is right or skipped. The password shows
  in `ps` while unzip runs (unzip has no other way). Zip AES encryption
  is still unsupported by Info-ZIP unzip 6.0.

- No OpenGL: GTK 3 loaded libGL and the Mesa driver (swrast) when it
  opened the display, only to pick visuals. `GDK_GL=disable` before GTK
  init, dropped again at startup so launched apps keep GL.
- Memory: the desktop process went from about 18 MiB at start (1920x1080)
  to 42 MiB after a day. The wallpaper is now an X pixmap, uploaded with a
  plain `XPutImage` (cairo's xlib upload keeps a shared memory pool), not
  a full screen of pixels kept in the process (8 MiB per 1920x1080
  monitor); large buffers always get their own mmap
  (`mallopt(M_MMAP_THRESHOLD)`), glibc's dynamic threshold had moved them
  into a heap that never shrinks after the first wallpaper change; a
  closed folder window gives its freed memory back (`malloc_trim`).
  Desktop measured under Xvfb: 18.4 -> 5.3 MiB at start, 22.1 -> 5.4 MiB
  after wallpaper changes.

- Trash: a bar on top of the trash view with an Empty Trash button
  (the right-click entry stays).
- Archives: Extract Here in the right-click menu, and Open (double
  click, Enter) extracts when no archive manager is installed. Uses what
  a base SliTaz has (busybox tar, unzip, cpio, dpkg-deb, rpm2cpio):
  tar and its gz/bz2/xz/lzma forms, zip, cpio, tazpkg, deb, rpm, single
  .gz/.bz2/.xz/.lzma files, zst when zstd is there. A single top-level
  item lands beside the archive, anything else in a folder named after
  it; nothing existing is replaced. Progress row with Cancel.
- Desktop: a thumbnail now shows as soon as it is ready (saved
  screenshot, image moved onto the desktop), not on the next hover.
- List view: the folder under a drag gets an orange frame, like the
  grid highlight (most themes drew nothing).
- Enter on a selected file opened it twice (the hidden search entry
  took the key too).

- Desktop Background (desktop right-click) opens `lxtaz-prefs
  appearance` instead of a dialog of its own: one editor for the
  wallpaper, with a wallpaper per light/dark mode. The package depends
  on lxtaz-prefs.
- Properties of one file of the user: an "Executable" box (chmod +x
  where r is set, or -x), applied at once, the Permissions line follows.
  Owner and group stay for a terminal, root files for Open as Root.
- Paste from a program that offers only `text/uri-list` on the clipboard
  no longer crashes LXTaz Files, desktop included (double free of the URI
  list). Entries that are not URIs are skipped: xfreerdp 2.0 answers with
  a raw Windows file descriptor after a file copy in the remote session.

- files.conf edited by hand while LXTaz Files runs: [files] is reloaded
  (zoom, sort, hidden files), a window close no longer writes the old
  values back. Unrelated writes ([desktop]) keep the unsaved settings.
  The config file monitor now lives with the instance, not the desktop.

- "New Empty File…" under "New Folder…" in the background menus (folder
  and desktop) and the window menu: same name popover, "New File" first.
- Desktop autostart only in the LXTaz session (`OnlyShowIn=LXTaz`):
  the classic LXDE session keeps `pcmanfm --desktop`.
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
- The terminal key is no longer saved in files.conf: an old default
  (sakura) stayed there for good. A hand-set value is kept.
- "Open as Root" in the folder and header menus: a root window on the
  current folder through lxtaz-su, shown when lxtaz-su is installed. As
  root: red "Root" banner on top, own instance (never joins the user's
  one on the session bus).
- Desktop menu under Openbox: "Add a Desktop" and "Remove a Desktop"
  (1 to 8), applied at once through EWMH and saved in the `<number>` of
  the user's Openbox config (`_OB_CONFIG_FILE`, rc.xml or lxde-rc.xml).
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
