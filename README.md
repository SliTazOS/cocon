# lxtaz — Modern tools from SliTaz for LXDE

Monorepo of small, fast, dependency-light **GTK3 tools** that modernize the
SliTaz LXDE/Openbox desktop. Each tool lives in its own directory, ships its
own SliTaz `receipt`, and is packaged as `lxtaz-<tool>`.

```
lxtaz/
├── LICENSE             <- MIT
├── README.md           <- this file
├── dash/               <- lxtaz-dash: fullscreen app menu/launcher (Super key)
├── ctrl/               <- lxtaz-ctrl: quick-settings dropdown (Ctrl+Super)
│   ├── CHANGELOG.md    <- change log
│   ├── TODO.md         <- active task list
│   ├── screenshot.png  <- live window crop
│   ├── receipt         <- SliTaz package (cookutils/tazpkg), PACKAGE=lxtaz-ctrl
│   ├── src/
│   │   ├── lxtaz-ctrl.c
│   │   └── Makefile
│   ├── po/             <- LINGUAS, POTFILES.in, Makefile, fr.po
│   ├── data/
│   │   ├── lxtaz-ctrl.desktop
│   │   ├── lxtaz-ctrl-daemon.desktop
│   │   ├── lxpanel-launchbar-snippet.txt
│   │   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/lxtaz-ctrl.{svg,png}
│   │       + 32x32/apps/lxtaz-ctrl-dark.png (dark-mode crescent, own art)
│   └── stuff/
│       ├── lxtaz-ctrl-panel-setup   <- adds the panel button, restarts lxpanel
│       └── lxpanel-batt-gray.patch  <- batt colors (needs wok cook for red-low)
└── dock/               <- lxtaz-dock: bottom dock, big favorite icons, autohide
    ├── receipt, src/lxtaz-dock.c, po/fr.po, data/*.desktop, data/icons/…
    └── README.md, CHANGELOG.md (same layout as dash/)
```

## Tools

| Tool | Package | What it does | Status |
|------|---------|--------------|--------|
| `dash/` | `lxtaz-dash` | Fullscreen GNOME-style app menu, instant search, app grid, toggled with the **Super** key | Done, shipped |
| `ctrl/` | `lxtaz-ctrl` | Quick-settings dropdown (Wi-Fi, Bluetooth, dark mode, sound, stats, session), toggled with **Ctrl+Super** | Done, v1 (1-click launchbar trigger, batt gray via config; see `ctrl/TODO.md` for the rest) |
| `dock/` | `lxtaz-dock` | Bottom dock with big favorite icons, autohide (shown on empty desktop, reveal on bottom edge), favorites shared with dash via `~/.config/lxtaz/favorites` | Done, v1 |
| … | `lxtaz-…` | Future LXDE tools (panel helpers, config utilities, …) go here | Planned |

## Conventions for new tools

- Directory: `lxtaz/<tool>/` with the same layout as `dash/`
  (`src/`, `data/`, `stuff/`, `receipt`, `README.md`).
- Package **and** binary share one name: `lxtaz-<tool>`
  (binary `lxtaz-<tool>`, icon `lxtaz-<tool>`, D-Bus id `org.slitaz.lxtaz.<tool>`).
- GTK3 + C preferred, no exotic dependencies (see `dash/` ≈ 700 lines, 0 deps
  beyond gtk+3/glib/X11).
- Docs in **English**; each tool README covers its own usage.
- English source strings + gettext: GUI strings via `_()`/`N_()`/`ngettext()`,
  one `po/` dir per tool (`fr.po` ships with dash), `.desktop` files carry
  inline `[fr]` translations.
- Hard renames, no compat shims: when a name changes, every reference
  (code, .desktop, receipt, helper, CSS, debug env var) moves with it.

## Build a tool / cook the package

```sh
# Dependencies (SliTaz)
sudo tazpkg get-install gtk+3-dev pkg-config

# Example: dash
cd dash/src && make

# SliTaz package (from the SliTaz cooker env)
sudo cook lxtaz-dash
```

## History

- Started as a single-directory project named **tazdash** (French docs).
- Renamed to **lxtaz** monorepo in September 2026: `tazdash/` → `lxtaz/dash/`,
  binary/package `tazdash` → **`lxtaz-dash`**, docs switched to English.
  No backward-compat aliases were kept (clean break).

## License

MIT (see LICENSE).
