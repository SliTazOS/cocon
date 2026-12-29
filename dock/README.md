# cocon-dock

Bottom **dock launcher** for SliTaz LXDE/Openbox: a centered bar with big
favorite icons (default 48px). Shown when no window is open on the current
desktop, hidden otherwise, revealed by touching the bottom edge with the
pointer. Third tool of the [cocon](../README.md) monorepo
("Modern tools from SliTaz for LXDE").

```
dock/                    <- this tool (package + binary: cocon-dock)
├── src/
│   ├── cocon-dock.c     <- the whole program (C, ~1150 lines, 0 exotic deps)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo, see Translate)
│   ├── LINGUAS, POTFILES.in, Makefile
│   └── fr.po            <- French translation
├── data/
│   ├── cocon-dock-daemon.desktop   <- XDG autostart (LXDE/Openbox at login)
│   └── icons/hicolor/...           <- project icon (SVG + PNG fallbacks)
└── stuff/               <- (empty for now)
```

Icon: three SliTaz-orange tiles over a bottom bar on a dark background.

## Favorites (shared with cocon-dash)

One desktop-id per line in `~/.config/cocon/favorites`
(`#` comments and blank lines ignored):

```
midori.desktop
cocon-files.desktop
```

Both tools watch the file (`GFileMonitor`) and reload live. No user file
yet, the first one found:

| File | Belongs to | Updated by |
|------|------------|------------|
| `~/.config/cocon/favorites` | the user | the dock, the dash, cocon-prefs |
| `/etc/xdg/cocon/favorites` | a flavor, a custom ISO, the admin | nobody: no package ships it |
| `/usr/share/cocon/favorites` | cocon-dock (`data/favorites`) | each package update |

The package list holds tazterm, cocon-files, firefox-official, toile,
tazhelper, filature-report: an app not installed is not shown, so each
flavor shows its own browser without a file of its own. None of the
three: the same built-in list. Until cocon-dock 117 the package shipped
the `/etc/xdg` file and an update replaced the flavor copy (the browser
left the dock); its post_install removes such a leftover copy, by md5.

Three ways to manage them:

1. **cocon-dash**: right-click a tile → add/remove; `Favorites` sidebar entry.
2. **Dock**: right-click an icon → remove; drag a `.desktop` file (file manager)
   or a dash tile onto the bar → add.
3. **cocon-prefs, page Dock** (`cocon-dock --prefs`, right-click Preferences):
   on/off switch, icon size, favorites with up/down/remove and a searchable
   list to add.

## Build

```sh
# SliTaz: build dependencies
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools xorg-libXi-dev
cd src && make
cd ../po && make   # .po -> .mo (msgfmt --check validates format strings)
```

Runtime deps: `gtk+3`, X11 (the binary links `libXi`, already a gtk+3
dependency), `cocon-prefs` (settings).

## Use

```sh
./src/cocon-dock                # toggle (single-instance)
./src/cocon-dock --show         # force show (no autohide)
./src/cocon-dock --hide         # hide
./src/cocon-dock --daemon       # background + autohide (default via autostart)
./src/cocon-dock --prefs        # runs cocon-prefs dock
./src/cocon-dock --size 48      # one-shot icon size (overrides dock.conf)
./src/cocon-dock --quit         # quit the instance
```

Icon size: `--size N` > `COCON_DOCK_SIZE` (tests) > `~/.config/cocon/dock.conf`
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
skip-taskbar windows don't count as normal windows) + `XQueryPointer` for
the bottom 4 px.

Click elsewhere: a click outside a revealed bar hides it at once. XInput2
raw press and release events on the root window: the app still receives
the click (no grab, no event replay). A press and release far apart is a
drag (a file onto the bar), not a click, so drop targets survive. The
2.5 s hold only applies when nobody clicks. A right-click menu keeps the
bar up while it is open.

Fullscreen: no reveal over a fullscreen app. EWMH `_NET_WM_STATE_FULLSCREEN`,
or a borderless window sized over the whole monitor for games and players
that never set the EWMH state; maximized windows (`MAXIMIZED_*`) still
reveal. A skip-taskbar fullscreen window (a game, the dash) suppresses the
dock too, and one alone is not taken for an empty desktop.

Bottom panel: `[panel] bottom=true` and `height=` in `panel.conf` are read
too (defaults: top, 30); the dock sits 10 px above the panel instead of
covering it. The reveal edge stays the screen bottom (now the panel) and
the hold zone is extended by the panel height, so moving up from the panel
to the dock keeps it shown. `panel.conf` changes are picked up live.

## Debug

```sh
COCON_DOCK_DEBUG=1 ./src/cocon-dock --quit   # apps + favorites + EWMH state
LC_ALL=C COCON_DOCK_DEBUG=1 ./src/cocon-dock --quit   # forced English UI
```

## Translate

Source strings are **English**. GUI strings go through gettext (`_()`
via `<glib/gi18n.h>`, domain `cocon-dock`); `.desktop` files carry inline
`[fr]`-style translations.

```sh
cd po
make update-pot   # regenerate cocon-dock.pot from POTFILES.in (after editing src)
make check        # msgfmt --check: validates every .po (7 messages for fr)
make install      # install .mo to /usr/share/locale (honors DESTDIR + PREFIX)
```

New language: copy `fr.po` to `<lang>.po`, fill in `msgstr`, add `<lang>`
(one code per line, no comments) to `LINGUAS`, then `make check`. The
wok receipt builds `po/` and installs the `.mo` files automatically.

## License

BSD (see ../LICENSE).
