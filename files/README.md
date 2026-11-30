# LXTaz Files (lxtaz-files)

Simple, fast and modern **file manager** for SliTaz LXDE/Openbox, born
from PCManFM fatigue (too many options, flaky drag and drop). Fifth tool
of the [lxtaz](../README.md) monorepo. GTK3 + C, one source file, no
dependency beyond gtk+3/gio (gvfs optional: trash and removable drives).

```
files/
├── src/lxtaz-files.c, Makefile
├── po/                  <- LINGUAS, POTFILES.in, Makefile, fr.po
└── data/
    ├── lxtaz-files.desktop
    ├── lxtaz-files-desktop.desktop  <- autostart entry for --desktop
    └── icons/hicolor/... <- orange folder on the lxtaz dark tile (SVG + PNG)
```

## What it does

- Header bar: back/forward, breadcrumb path bar (keeps the deeper trail
  when going up), search, grid/list toggle, one small menu.
- Places sidebar (GtkPlacesSidebar): home, desktop, bookmarks
  (`~/.config/gtk-3.0/bookmarks`, shared with pcmanfm), drives, trash.
  No network browsing, by design (local-only mode is off only because
  GTK hides the trash with it).
- Grid (zoom 32-128, Ctrl+wheel) or list (sortable columns), folders
  first, live folder monitor, image thumbnails from/to the freedesktop
  cache `~/.cache/thumbnails/normal`.
- Copy, cut, paste (clipboard format compatible with pcmanfm/nautilus),
  trash, delete, restore, empty trash, rename, new folder and new empty
  file in a popover, properties with recursive folder size and an
  Executable box for your own files, Open With, terminal here (the SliTaz `terminal` wrapper by default, TazTerm; it
  starts in the folder).
- Trash view: a bar on top with an Empty Trash button.
- Archives: Extract Here in the right-click menu, and double click
  extracts when no archive manager is installed. No dependency: busybox
  tar, unzip, cpio, dpkg-deb and rpm2cpio do the work (tar.gz/bz2/xz/
  lzma, zip, cpio, tazpkg, deb, rpm, single compressed files). The
  content never overwrites anything: one item goes beside the archive,
  several go in a folder named after it.
  Compress… makes one archive of the selection in the current folder
  (tar.gz, tar; tar.xz, tar.bz2, zip when xz, bzip2, zip are installed).
- File operations run in a worker thread: progress row with cancel
  after 0.5 s, conflict dialog (Skip, Keep Both, Replace / Merge,
  Apply to all). A cross-filesystem move deletes each source only once
  it is copied.

## Drag and drop

Done by hand so a multi-selection always drags: a press on a selected
item keeps the selection, select-only happens on release when no drag
started. Drop on a folder item, the view background, a path bar button
or a sidebar place.

| Drop | Action |
|------|--------|
| same filesystem | move |
| other filesystem | copy |
| Ctrl / Shift / Ctrl+Shift | copy / move / link |
| into its own folder or into itself | nothing |
| Ctrl-drop into its own folder | duplicate "name (copy)" |
| onto Trash | move to trash |

## Keys

| Key | Action |
|-----|--------|
| Ctrl+L, `/`, `~` | type a location |
| typing | filter the current folder (Ctrl+F) |
| Backspace, Alt+Up | parent folder |
| Alt+Left / Alt+Right / Alt+Home | back / forward / home |
| Ctrl+C / Ctrl+X / Ctrl+V | copy / cut / paste |
| Delete / Shift+Delete | trash / delete permanently |
| F2, Ctrl+Shift+N | rename, new folder |
| Ctrl+H | hidden files |
| Ctrl+1 / Ctrl+2, Ctrl+= / Ctrl+- / Ctrl+0 | grid / list, zoom |
| F4, Alt+Enter, F5 | terminal, properties, reload |
| Ctrl+N, Ctrl+W, Ctrl+Q | new window, close, quit all |

## Config

`~/.config/lxtaz/files.conf` (`[files]`, written when a window closes):
`view=grid|list`, `icon-size`, `show-hidden`, `sort=name|size|mtime|type`,
`sort-reversed`, `width`, `height`, `sidebar`, `archive`, `terminal=terminal`.

`[desktop]`, written by lxtaz-prefs (Appearance): `wallpaper=/path`,
`wallpaper-mode=fill|fit|center|tile|stretch|color`,
`background=#rrggbb`. Without it, the first run reads pcmanfm's
`~/.config/pcmanfm/{default,LXDE}/desktop-items-0.conf`, else our own
`/usr/share/lxtaz/wallpapers/slitaz-dark.jpg` (or `slitaz-light.jpg` when
the GTK theme is not a dark one).
The desktop watches the file: another program (lxtaz-ctrl dark mode)
changes the wallpaper by rewriting `[desktop]`.

## Build, test

```sh
cd files/src && make && ./lxtaz-files ~/Images
sudo make install PREFIX=/usr/local && sudo make -C ../po install PREFIX=/usr/local
sudo make uninstall PREFIX=/usr/local
```

`LXTAZ_FILES_DEBUG=1` logs navigation, monitor events, drops, operations,
status text and (with no selection) every visible item box in root
coordinates: enough to drive headless XTest tests on a private Xvfb.

Performance note: the icon view gets fixed cell sizes (one ellipsized
name line), otherwise GtkIconView measures every name with Pango
(5000 files: 1.1 s layout, 0.13 s with fixed sizes).

## Desktop

`lxtaz-files --desktop` replaces `pcmanfm --desktop`. It runs in the
same single instance as the windows (a later `lxtaz-files` opens its
window there, and the other way round), so drag and drop between the
desktop and a window is plain in-process drag and drop.

- One undecorated desktop-type window per monitor paints the wallpaper;
  the same picture is set as the root pixmap (`_XROOTPMAP_ID`, Esetroot
  style) for pseudo-transparent panels such as lxpanel.
- The primary monitor shows `~/Desktop` (XDG desktop dir) as an
  automatic grid filled column by column inside the work area (panels
  and docks reserve their space), sorted by name, folders first, no
  hidden files. Same model, monitor, thumbnails, clipboard, operations
  and drag and drop as a folder window; rubber band selection.
- Right click on the background: New Folder, New Empty File, Paste,
  Select All | Open Terminal Here | under Openbox Add a Desktop, Remove
  a Desktop (1 to 8, applied at once and saved in the Openbox config of
  the user) | Desktop Background, Take a Screenshot. The window manager
  root menu is never shown.
- Folders open in a new window. Keys: arrows (Shift extends), Enter,
  F2, Delete, Ctrl+A/C/X/V, Ctrl+Shift+N, Alt+Enter, F4, F5, Esc.
- Desktop Background opens lxtaz-prefs on its Appearance page (one
  wallpaper per light/dark mode); the desktop follows `files.conf` live.

Session: the package installs `/etc/xdg/autostart/lxtaz-files-desktop.desktop`
with `OnlyShowIn=LXTaz`: it draws the desktop in the LXTaz session (`lxtaz`
package), pcmanfm keeps it in the classic LXDE session. No copy in
`~/.config/autostart`: a user entry there overrides the system one and
starts the desktop in every session.
