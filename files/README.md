# Cocon Files (cocon-files)

Simple, fast and modern **file manager** for SliTaz LXDE/Openbox, born
from PCManFM fatigue (too many options, flaky drag and drop). Fifth tool
of the [cocon](../README.md) monorepo. GTK3 + C, one source file, no
dependency beyond gtk+3/gio. USB drives mount through cocon-ctrl-helper
(cocon-ctrl), no gvfs, udisks2 or polkit; gvfs-udisks2 takes over when
installed.

```
files/
├── src/cocon-files.c, Makefile
├── po/                  <- LINGUAS, POTFILES.in, Makefile, fr.po
└── data/
    ├── cocon-files.desktop
    ├── cocon-files-desktop.desktop  <- autostart entry for --desktop
    └── icons/hicolor/... <- orange folder on the cocon dark tile (SVG + PNG)
```

## What it does

- Header bar: back/forward, breadcrumb path bar (keeps the deeper trail
  when going up), search, grid/list toggle, one small menu. A traditional
  File/Edit/View/Go/Bookmarks/Help menubar is also available; toggle it
  from View or with Ctrl+M.
- Places sidebar (GtkPlacesSidebar): home, desktop, bookmarks
  (`~/.config/gtk-3.0/bookmarks`, shared with pcmanfm; Add to Bookmarks,
  Ctrl+D), drives, trash, connected servers. No network browsing, by
  design: a server is reached by its address (see Servers).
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

## USB drives

Without gvfs, GIO only knows what is already mounted: the sidebar would
never offer a plugged USB key. So cocon-files lists the USB partitions
itself, mounted or not, in a section under the places (`/sys/block`
devices under a USB host, partitions or the bare disk, labels from
`/dev/disk/by-label`, refreshed on `/dev` and `/proc/mounts` changes).
A drive keeps its row whatever its state.

- A click on an unmounted drive runs
  `cocon-su /usr/libexec/cocon-ctrl-helper mount sdb1 USER` (`doas -n`
  without cocon-su). Admins (wheel) need no password with the default
  `/etc/doas.conf` rule, others give the root password. The helper
  mounts in `/media/USER/LABEL`, `nosuid,nodev`, owned by the user on
  vfat, exfat and ntfs, then the window opens it.
- A mounted drive opens on click, takes drops (as a path bar button), is
  highlighted while you browse it, and has an eject button
  (`helper umount sdb1`).
- GIO lists the same mount in the GTK sidebar, with an unmount button
  that runs a plain `umount` (refused to a user): a filter on the
  sidebar's list hides that row for a USB device mounted in `/media`.
- The drives go with Computer, the bookmarks come last: a second
  GtkPlacesSidebar under the drives shows only the bookmarks (filter on
  the rows' `section-type`, GTK 3.22 private enum, bookmarks = 4), so
  they keep reorder, rename and drop to add; the first one shows all
  but them. One scrolled column holds both and the drives.
- The helper takes a block name from `/sys/class/block`, never a path,
  refuses anything not on USB, and reads the user from doas
  (`DOAS_USER`); the USER argument only counts without doas (su).
- Off when gvfs-udisks2 is installed (its volume monitor does it all),
  for a root window, and without cocon-ctrl-helper.

## Servers

Connect to Server… (menu) takes an address: `sftp://user@host/folder`,
`user@host` (sftp is the default) or `ftp://host/`. Ctrl+L takes full
addresses, and a server folder bookmarked with Ctrl+D comes back
with a click. Opening a folder that is not mounted mounts it with
`g_file_mount_enclosing_volume`: GtkMountOperation asks the password,
the server shows in the sidebar with an eject button, its bookmarks
with the remote icon and "folder on host" as name. Copy, move, rename
work as on a local folder (GIO). No trash there (not supported by
gvfs): Delete asks once to delete the items permanently, as on a FAT
key. Thumbnails, Compress and Extract stay local only.

The work is done by the gvfs package (gvfsd-sftp, gvfsd-ftp), no other
dependency. gvfsd-sftp runs `ssh`: OpenSSH, or dropbear's dbclient on a
SliTaz without OpenSSH. dbclient ignores the OpenSSH options of gvfs and
works, but it asks about an unknown host key in its own words and gvfs
waits forever. So when `ssh -V` says Dropbear, files checks the key
first (`ssh -T -oBatchMode\ yes host true`, no tty):

- unknown key: a dialog shows its fingerprint; Connect runs `ssh -y` to
  store it in `~/.ssh/known_hosts` (the fingerprint must be the same),
  then mounts;
- changed key: refused, with how to remove the old line;
- known key or any other error: straight to the mount (gvfs reports).

The server needs an SFTP server: OpenSSH has one, dropbear uses
`sftp-server` (our `sftp-server` package).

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
| Ctrl+L, `/`, `~` | type a location (or a server address) |
| Ctrl+D | add the folder to the bookmarks |
| typing | filter the current folder (Ctrl+F) |
| Backspace, Alt+Up | parent folder |
| Alt+Left / Alt+Right / Alt+Home | back / forward / home |
| Ctrl+C / Ctrl+X / Ctrl+V | copy / cut / paste |
| Delete / Shift+Delete | trash / delete permanently |
| F2, Ctrl+Shift+N | rename, new folder |
| Ctrl+H | hidden files |
| Ctrl+1 / Ctrl+2, Ctrl+= / Ctrl+- / Ctrl+0 | grid / list, zoom |
| Ctrl+M | show or hide the menubar |
| F4, Alt+Enter, F5 | terminal, properties, reload |
| Ctrl+N, Ctrl+W, Ctrl+Q | new window, close, quit all |

## Config

`~/.config/cocon/files.conf` (`[files]`, written when a window closes):
`view=grid|list`, `icon-size`, `show-hidden`, `sort=name|size|mtime|type`,
`sort-reversed`, `show-menubar`, `width`, `height`, `sidebar`, `archive`,
`terminal=terminal`.

`[desktop]`, written by cocon-prefs (Appearance): `wallpaper=/path`,
`wallpaper-mode=fill|fit|center|tile|stretch|color`,
`background=#rrggbb`. Without it, the first run reads pcmanfm's
`~/.config/pcmanfm/{default,LXDE}/desktop-items-0.conf`, else our own
`/usr/share/cocon/wallpapers/slitaz-dark.jpg` (or `slitaz-light.jpg` when
the GTK theme is not a dark one).
The desktop watches the file: another program (cocon-ctrl dark mode)
changes the wallpaper by rewriting `[desktop]`.

## Build, test

```sh
cd files/src && make && ./cocon-files ~/Images
sudo make install PREFIX=/usr/local && sudo make -C ../po install PREFIX=/usr/local
sudo make uninstall PREFIX=/usr/local
```

`COCON_FILES_DEBUG=1` logs navigation, monitor events, drops, operations,
status text and (with no selection) every visible item box in root
coordinates: enough to drive headless XTest tests on a private Xvfb.

Performance note: the icon view gets fixed cell sizes (one ellipsized
name line), otherwise GtkIconView measures every name with Pango
(5000 files: 1.1 s layout, 0.13 s with fixed sizes).

## Desktop

`cocon-files --desktop` replaces `pcmanfm --desktop`. It runs in the
same single instance as the windows (a later `cocon-files` opens its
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
- Desktop Background opens cocon-prefs on its Appearance page (one
  wallpaper per light/dark mode); the desktop follows `files.conf` live.

Session: the package installs `/etc/xdg/autostart/cocon-files-desktop.desktop`
with `OnlyShowIn=Cocon`: it draws the desktop in the Cocon session (`cocon`
package), pcmanfm keeps it in the classic LXDE session. No copy in
`~/.config/autostart`: a user entry there overrides the system one and
starts the desktop in every session.
