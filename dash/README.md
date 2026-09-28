# lxtaz-dash

Lightweight **GTK3 GNOME-style menu/launcher** for SliTaz and its LXDE/Openbox
desktop. Fullscreen overlay, instant search, app grid, toggled with the
**Super** key. First tool of the [lxtaz](../README.md) monorepo
("Modern tools from SliTaz for LXDE").

```
dash/                    <- this tool (package + binary: lxtaz-dash)
├── receipt              <- SliTaz package (cookutils/tazpkg)
├── src/
│   ├── lxtaz-dash.c     <- the whole program (C, ~700 lines, 0 exotic deps)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo, see Translate)
│   ├── LINGUAS, POTFILES.in, Makefile
│   └── fr.po            <- French translation
├── data/
│   ├── lxtaz-dash.desktop          <- .desktop entry (launcher, lxtaz-dash icon)
│   ├── lxtaz-dash-daemon.desktop   <- XDG autostart (LXDE/Openbox at login)
│   ├── openbox-rc-snippet.xml      <- fallback Super keybinds
│   └── icons/hicolor/scalable/apps/lxtaz-dash.svg  <- project icon
└── stuff/
    └── lxtaz-dash-openbox-setup    <- installs the keybind into rc.xml
```

Icon: 2×2 application grid with diagonal SliTaz-orange/white tiles on the
dark rounded tile shared with lxtaz-ctrl (white = ctrl knobs). SVG in
hicolor/scalable + PNG 22/24/32/48 fallbacks (lxpanel/GTK2 render SVG
black).

## Build

```sh
# SliTaz: build dependencies
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
cd src && make
cd ../po && make   # .po -> .mo (msgfmt --check validates format strings)
```

Runtime deps: `gtk+3`, X11 — already present on SliTaz LXDE.
Binary ~50–100 KB, no tracker, no GNOME daemon, no Python.

## Use

```sh
./src/lxtaz-dash            # toggle the menu (single-instance)
./src/lxtaz-dash --toggle   # same, bind this one in Openbox
./src/lxtaz-dash --show     # force show
./src/lxtaz-dash --hide     # hide
./src/lxtaz-dash --daemon   # background + Super key (default via autostart)
./src/lxtaz-dash --quit     # quit the instance
```

Keys inside the menu: **Super** or **Escape** = close, **Enter** = launch the
1st result, just type to filter (AND logic over words, case-insensitive,
matches name + description + exec + keywords). **Right-click** a tile to
add/remove it from favorites (`Favorites` sidebar entry, shared live with
`lxtaz-dock` via `~/.config/lxtaz/favorites`); tiles can also be dragged
onto the dock.

Right of the search bar, two flat icon buttons (hidden when the app is not
installed): **Packages** opens `spk-gui.desktop` (through `tazbox su`), the
**power** icon runs `lxtaz-logout` (log out / restart / shut down choice, then
its own confirmation). When no application matches, the grid offers
**Search "<text>" in packages…** (Enter does the same): it runs
`spk-gui <text>` directly as the user, no shell involved; spk-gui relaunches
itself as root when an install is asked.

> Note: focus always returns to the search field (even after clicking a
> category), so typing + Enter works at all times.
> The grid is a `GtkGrid` with fixed tiles (128×120, icons normalized to
> 48×48): constant size however many apps match, no ghost cells (a FlowBox
> would stretch tiles).

## Debug

```sh
LXTAZ_DASH_DEBUG=1 ./src/lxtaz-dash --daemon   # per-category counts + test queries
LC_ALL=C LXTAZ_DASH_DEBUG=1 ./src/lxtaz-dash --quit   # same, forced English UI locale
```

## Translate

Source strings are **English**. GUI strings go through gettext (`_()`,
`N_()`, `ngettext()` via `<glib/gi18n.h>`, domain `lxtaz-dash`); `.desktop`
files carry inline `[fr]`-style translations.

```sh
cd po
make update-pot   # regenerate lxtaz-dash.pot from POTFILES.in (after editing src)
make check        # msgfmt --check: validates every .po (14 messages for fr)
make install      # install .mo to /usr/share/locale (honors DESTDIR + PREFIX)
```

New language: copy `fr.po` to `<lang>.po`, fill in `msgstr`, add `<lang>`
(one code per line, no comments) to `LINGUAS`, then `make check`. The
`receipt` builds `po/` and installs the `.mo` files automatically.

## Super key: how it works

1. **Primary method** — `lxtaz-dash --daemon` (started by
   `/etc/xdg/autostart/lxtaz-dash-daemon.desktop` at LXDE login) *observes*
   the key stream with XRecord (libXtst) and toggles the menu on a **single
   press** of `Super_L`/`Super_R` (press without any other key + release),
   like GNOME. Nothing is grabbed: Openbox keeps every `W-*` binding, and a
   Super pressed with Ctrl/Alt/Shift held is ignored (Ctrl+Super belongs to
   lxtaz-ctrl). Cold start of the whole UI is ~60 ms; the daemon only saves
   the hotkey, not time.
2. **Openbox fallback** — without the daemon, the
   `Super_L/R -> lxtaz-dash --toggle` keybind works too (but Openbox fires it
   on the key press, so `W-e` style chords open the menu as well):
   ```sh
   sudo ./stuff/lxtaz-dash-openbox-setup --system   # system-wide
   ./stuff/lxtaz-dash-openbox-setup                 # current user only
   ```

## Make it the default SliTaz LXDE menu

1. Build the package: `tazdev -c` / `cook lxtaz-dash` with `receipt`.
2. The package installs the binary, the `.desktop`, the daemon autostart and
   the openbox helper.
3. To replace the default lxpanel menu: keep lxpanel for the taskbar but bind
   Super to Lxtaz Dash (the GNOME/Windows standard users expect).

## License

BSD (see ../LICENSE).
