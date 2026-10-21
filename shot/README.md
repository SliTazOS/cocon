# lxtaz-shot

Small **screenshot** tool for SliTaz LXDE/Openbox: whole screen, active
window or a mouse-picked area, then a preview window to save, copy or
open the image. Part of the [lxtaz](../README.md) monorepo. GTK3 only,
works on any X11 desktop.

Replaces the `Alt+Print` → `mtpaint -s` keybind (a whole paint program
for one grab). `scrot` and `import` stay usable but have no area picker,
no preview and no clipboard.

```
shot/                    <- this tool (package + binary: lxtaz-shot)
├── src/
│   ├── lxtaz-shot.c     <- the whole program (C, ~800 lines, gtk+3 only)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo), fr.po
├── data/
│   ├── lxtaz-shot.desktop    <- menu entry (Accessories + Graphics)
│   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/lxtaz-shot.{svg,png}
└── CHANGELOG.md
```

## Build

```sh
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
cd src && make
cd ../po && make
```

Runtime deps: `gtk+3` — already present on SliTaz LXDE.

## Use

```sh
lxtaz-shot                  # options window: delay + Screen / Window / Area buttons
lxtaz-shot -f               # whole screen -> preview
lxtaz-shot -w               # active window (with its frame) -> preview
lxtaz-shot -a               # drag a rectangle; Escape or right click cancels
lxtaz-shot -a -d 5          # wait 5 s first
lxtaz-shot -o shot.png      # whole screen to a file, no preview (.png/.jpg)
lxtaz-shot -w -c            # active window to the clipboard, no preview
lxtaz-shot --help
```

Preview window: **Save** (Enter) writes `~/Images/Screenshot-YYYY-MM-DD-HHMMSS.png`
(`XDG_PICTURES_DIR`, else `~/Images`, else `$HOME`; the name and folder are
editable, `.jpg` saves a JPEG), **Copy**, **Open with...** (saves, then opens
in the chosen app, e.g. mtpaint to annotate), **Retake**, Escape closes.
The saved path is printed on stdout.

Exit status: 0 on success, 1 when cancelled (options dialog, area pick)
or when saving fails in `-o` mode.

Suggested Openbox keybinds (`rc.xml`):

| Key | Command |
|-----|---------|
| `Print` | `lxtaz-shot -f` |
| `Alt+Print` | `lxtaz-shot -w` |
| `Shift+Print` | `lxtaz-shot -a` |

## How it works

- Every mode reads the X root window once, through a fresh cairo xlib
  surface per grab (GDK's cached root surface asserts on a second grab in
  the same process, i.e. Retake).
- Window mode crops that grab to the frame extents of `_NET_ACTIVE_WINDOW`,
  so overlapping or composited windows look exactly as on screen. No active
  window (empty desktop) = whole screen.
- Area mode shows the frozen grab in a fullscreen override-redirect popup
  (covers panels and docks), grabs mouse + keyboard (retried while Openbox
  still holds the Print key grab) and draws a dimmed rubber band.
- Our own dialogs hide 300 ms before the grab so they never show up in it.
- Clipboard: X selections die with their owner. Unless a clipboard manager
  takes the image, `lxtaz-shot` stays alive, hidden, until another app owns
  the clipboard, then exits.

Not supported: Wayland (would need xdg-desktop-portal), mouse cursor in the
shot (XFixes), annotation (use **Open with...**).

Debug: `LXTAZ_SHOT_DEBUG=1` logs the screen size, the window geometry and
the clipboard state to stderr.

## License

BSD (see ../LICENSE).
