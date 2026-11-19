# lxtaz-dock

Bottom **dock launcher** for SliTaz LXDE/Openbox: a centered bar with big
favorite icons (default 48px). Shown when no window is open on the current
desktop, hidden otherwise, revealed by touching the bottom edge with the
pointer. Third tool of the [lxtaz](../README.md) monorepo
("Modern tools from SliTaz for LXDE").

```
dock/                    <- this tool (package + binary: lxtaz-dock)
├── src/
│   ├── lxtaz-dock.c     <- the whole program (C, ~1000 lines, 0 exotic deps)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo, see Translate)
│   ├── LINGUAS, POTFILES.in, Makefile
│   └── fr.po            <- French translation
├── data/
│   ├── lxtaz-dock.desktop          <- menu entry Settings > LXTaz Dock (preferences)
│   ├── lxtaz-dock-daemon.desktop   <- XDG autostart (LXDE/Openbox at login)
│   └── icons/hicolor/...           <- project icon (SVG + PNG fallbacks)
└── stuff/               <- (empty for now)
```

Icon: three SliTaz-orange tiles over a bottom bar on a dark background.

## Favorites (shared with lxtaz-dash)

One desktop-id per line in `~/.config/lxtaz/favorites`
(`#` comments and blank lines ignored):

```
midori.desktop
lxtaz-files.desktop
```

Both tools watch the file (`GFileMonitor`) and reload live. No user file
yet: the system default `/etc/xdg/lxtaz/favorites` (shipped by the package
as `data/favorites`: tazterm, lxtaz-files, tazhelper, filature-report; the
distro flavors overlay it to add their browser), else the same built-in list.

Three ways to manage them:

1. **lxtaz-dash**: right-click a tile → add/remove; `Favorites` sidebar entry.
2. **Dock**: right-click an icon → remove; drag a `.desktop` file (file manager)
   or a dash tile onto the bar → add.
3. **`lxtaz-dock --prefs`** (menu Settings > LXTaz Dock): on/off switch,
   list with Add/Remove/Up/Down + icon size.

## Build

```sh
# SliTaz: build dependencies
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
cd src && make
cd ../po && make   # .po -> .mo (msgfmt --check validates format strings)
```

Runtime deps: `gtk+3`, X11 — already present on SliTaz LXDE.

## Use

```sh
./src/lxtaz-dock                # toggle (single-instance)
./src/lxtaz-dock --show         # force show (no autohide)
./src/lxtaz-dock --hide         # hide
./src/lxtaz-dock --daemon       # background + autohide (default via autostart)
./src/lxtaz-dock --prefs        # on/off, favorites + icon size
./src/lxtaz-dock --size 48      # one-shot icon size (overrides dock.conf)
./src/lxtaz-dock --quit         # quit the instance
```

Icon size: `--size N` > `LXTAZ_DOCK_SIZE` (tests) > `~/.config/lxtaz/dock.conf`
(`[dock] size=`) > 48. Clamped to 32–96.

On/off: `[dock] enabled=false` in `dock.conf` (the preferences switch).
The autostart entry stays, `--daemon` then exits at once. Turning it
off stops the running dock; turning it on from the menu starts it
right away.

Behavior: pure overlay, no strut — maximized windows keep their geometry and
the bar floats above them (`keep_above`). The bar never steals focus
(`accept_focus=FALSE`): clicking an icon launches without focusing the dock.
Poll every 200 ms: EWMH `_NET_CLIENT_LIST` / `_NET_CURRENT_DESKTOP` /
`_NET_WM_DESKTOP` / `_NET_WM_WINDOW_TYPE` / `_NET_WM_STATE` (hidden and
skip-taskbar windows don't count) + `XQueryPointer` for the bottom 4 px.

## Debug

```sh
LXTAZ_DOCK_DEBUG=1 ./src/lxtaz-dock --quit   # apps + favorites + EWMH state
LC_ALL=C LXTAZ_DOCK_DEBUG=1 ./src/lxtaz-dock --quit   # forced English UI
```

## Translate

Source strings are **English**. GUI strings go through gettext (`_()`
via `<glib/gi18n.h>`, domain `lxtaz-dock`); `.desktop` files carry inline
`[fr]`-style translations.

```sh
cd po
make update-pot   # regenerate lxtaz-dock.pot from POTFILES.in (after editing src)
make check        # msgfmt --check: validates every .po (7 messages for fr)
make install      # install .mo to /usr/share/locale (honors DESTDIR + PREFIX)
```

New language: copy `fr.po` to `<lang>.po`, fill in `msgstr`, add `<lang>`
(one code per line, no comments) to `LINGUAS`, then `make check`. The
wok receipt builds `po/` and installs the `.mo` files automatically.

## License

BSD (see ../LICENSE).
