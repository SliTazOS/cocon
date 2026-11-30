# LXTaz — the SliTaz desktop

LXTaz is the desktop of SliTaz: a light GTK3 desktop built on Openbox and
lxsession, with its own panel, dock, app menu, quick settings, file
manager, login manager and preferences. It runs as the "LXTaz Desktop"
session, next to the classic "LXDE Desktop" that stays untouched.

This monorepo holds its small, fast, dependency-light **GTK3 tools**. Each
tool lives in its own directory and is packaged as `lxtaz-<tool>`
(receipts live in the SliTaz wok only, `lxtaz-<tool>/receipt`, `VERSION`
= lxtaz hg rev).

## Origins and thanks

LXTaz was born in 2026 as a handful of apps to modernize the LXDE desktop
of SliTaz, and grew, one tool at a time, into a full desktop. It owes a
lot to the projects it stands on:

- **LXDE**: for many years the light desktop of SliTaz. LXTaz keeps its
  spirit (small, fast, one tool per job) and still runs on its parts:
  lxsession starts the session, lxappearance and the LXDE session itself
  stay available. The `LX` in the name is a nod to it.
- **Openbox**: the window manager underneath, with obconf for its themes.
- **GTK** and **GLib**, which every tool is written with.

LXTaz is **not an LXDE project**: it is made by the SliTaz team, and its
bugs belong to SliTaz (https://bugs.slitaz.org, forum.slitaz.org), not to
LXDE or LXQt. Many thanks to the LXDE and Openbox developers for the
ground we build on.

```
lxtaz/
├── LICENSE             <- BSD
├── README.md           <- this file
├── dash/               <- lxtaz-dash: fullscreen app menu/launcher (Super key)
├── ctrl/               <- lxtaz-ctrl: quick-settings dropdown (Ctrl+Super)
│   ├── CHANGELOG.md    <- change log
│   ├── TODO.md         <- active task list
│   ├── screenshot.png  <- live window crop
│   ├── src/
│   │   ├── lxtaz-ctrl.c
│   │   └── Makefile
│   ├── po/             <- LINGUAS, POTFILES.in, Makefile, fr.po
│   ├── data/
│   │   ├── lxtaz-ctrl.desktop
│   │   ├── lxtaz-ctrl-daemon.desktop
│   │   ├── lxpanel-launchbar-snippet.txt
│   │   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/lxtaz-ctrl.{svg,png}
│   └── stuff/
│       ├── lxtaz-ctrl-panel-setup   <- adds the panel button, restarts lxpanel
│       └── lxpanel-batt-gray.patch  <- batt colors (needs wok cook for red-low)
├── dock/               <- lxtaz-dock: bottom dock, big favorite icons, autohide
│   ├── src/lxtaz-dock.c, po/fr.po, data/*.desktop, data/icons/…
│   └── README.md, CHANGELOG.md (same layout as dash/)
├── dm/                 <- lxtaz-dm: login manager (greeter + daemon), replaces slim
│   ├── src/lxtaz-dm.c, po/fr.po, data/dm.conf, stuff/lxtaz-dm.init
│   └── README.md, CHANGELOG.md
├── files/              <- lxtaz-files: simple, fast file manager + desktop (icons, wallpaper)
│   ├── src/lxtaz-files.c, po/fr.po, data/lxtaz-files.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── shot/               <- lxtaz-shot: screenshot (screen, window, area) + preview
│   ├── src/lxtaz-shot.c, po/fr.po, data/lxtaz-shot.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── remote/             <- lxtaz-remote: remote terminal and file copy over SSH (saved servers)
│   ├── src/lxtaz-remote.c, po/fr.po, data/lxtaz-remote.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── edit/               <- lxtaz-edit: text/code editor, Markdown viewer, follows agent edits
│   ├── src/lxtaz-edit.c, po/fr.po, data/{syntax,tools}/, data/lxtaz-edit.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── mon/                <- lxtaz-mon: system monitor (graphs + apps grouped by .desktop)
│   ├── src/lxtaz-mon.c, po/fr.po, data/lxtaz-mon.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── player/             <- lxtaz-player: light media player (ffmpeg-lite + ALSA)
│   ├── src/lxtaz-player.c, po/fr.po, data/lxtaz-player.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── image/              <- lxtaz-image: light image viewer and editor (zoom, slideshow, rotate, crop)
│   ├── src/lxtaz-image.c, po/fr.po, data/plugins/, data/lxtaz-image.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── panel/              <- lxtaz-panel: top panel (windows, clock, status, notifications, tray)
├── prefs/              <- lxtaz-prefs: LXTaz Desktop Preferences (one window for every setting)
├── lock/               <- lxtaz-lock: screen lock (Xlib + Xft, setuid root, Super+L)
├── icons/              <- lxtaz-icons: shared lxtaz-* tiles in hicolor (Wi-Fi, disk, battery...)
├── session/            <- lxtaz: "LXTaz Desktop" session (lxtaz-session) + meta package
└── wallpapers/         <- lxtaz-wallpapers: slitaz-dark.jpg, slitaz-light.jpg
```

## Tools

| Tool | Package | What it does | Status |
|------|---------|--------------|--------|
| `dash/` | `lxtaz-dash` | Fullscreen GNOME-style app menu, instant search, app grid, toggled with the **Super** key | Done, shipped |
| `ctrl/` | `lxtaz-ctrl` | Quick-settings dropdown (Wi-Fi, Bluetooth, dark mode, sound, stats, session), toggled with **Ctrl+Super** | Done, v1 (1-click launchbar trigger, batt gray via config; see `ctrl/TODO.md` for the rest) |
| `dock/` | `lxtaz-dock` | Bottom dock with big favorite icons, autohide (shown on empty desktop, reveal on bottom edge), favorites shared with dash via `~/.config/lxtaz/favorites` | Done, v1 |
| `files/` | `lxtaz-files` | Simple, fast file manager: path bar, local places, grid/list, thumbnails, threaded copy/move with conflict dialog, reliable multi-selection drag and drop; `--desktop` draws the wallpaper and ~/Desktop icons (replaces `pcmanfm --desktop`) | In test |
| `dm/` | `lxtaz-dm` | Login manager replacing slim: GTK3 greeter with theme colors (clock, user, password, session list, power), root daemon with shadow login, X11 and Wayland sessions, autologin once per boot | In test |
| `shot/` | `lxtaz-shot` | Screenshot of the whole screen, the active window or a mouse-picked area, preview to save / copy / open, script mode (`-o`, `-c`); replaces the `mtpaint -s` Print keybind | In test |
| `remote/` | `lxtaz-remote` | Remote terminal and file copy over SSH: saved servers, Open Terminal (ssh), Send Files / Send Folder / Download (scp) in a terminal, password asked by ssh itself and never stored, dropbear or openssh; replaces `tazbox ssh` and scp-box | In test |
| `edit/` | `lxtaz-edit` | Light text and code editor for humans and AI agents: tabs, syntax colors from nanorc files (sh and wok receipts, C, Markdown, then nano's), a Markdown viewer with outline, tables, tasks and code blocks, open files followed live (an agent's change reloads in place, changed lines in amber, one undo step), action plugins as shell scripts with an output panel, Check / Format | In test |
| `mon/` | `lxtaz-mon` | System monitor: live graphs for processor, memory, network and disks in a 2x2 grid, a Processes page with the applications grouped with their icon (Firefox and its helpers on one row), search, end process; replaces `lxtask` | In test |
| `player/` | `lxtaz-player` | Light media player for video and sound files: decode-only FFmpeg from `ffmpeg-lite` (about 2 MB on the ISO) and ALSA, no SDL, gstreamer or pulseaudio; play/pause, seek bar, volume, fullscreen with autohidden controls, cover and title for music, drag and drop, files played in a row | In test |
| `image/` | `lxtaz-image` | Light image viewer for what gdk-pixbuf loads (PNG, JPEG, animated GIF, SVG...): walks the images of a folder, zoom at the pointer, fullscreen, slideshow, move to the trash; one image in memory at a time. Edits: rotate, flip, crop, selection as a new image, pencil, color picker, undo, save as PNG or JPEG; plugins as executables called with `in.png out.png` (grayscale, invert, pixelate, resize shipped) and a `--convert` mode without window | Milestone 4, not released |
| `panel/` | `lxtaz-panel` | Top panel: SliTaz button, desktops, window list, clock at the exact center with calendar and notification history, status block (network, Bluetooth, sound, battery), notification server, XEmbed tray; replaces lxpanel in the LXTaz session | In test |
| `prefs/` | `lxtaz-prefs` | Desktop preferences: one window for appearance (light/dark, wallpaper), panel, dock, default applications, mouse/keyboard/touchpad, Openbox windows, startup entries and login (lxtaz-dm); each tool keeps its own config file (spec in `prefs/README.md`); opened from the lxtaz-ctrl gear | In test |
| `lock/` | `lxtaz-lock` | Screen lock: black screen and a password field, the session and its windows stay open; checks the user's own password in /etc/shadow (setuid root, root dropped at once), Xlib + Xft, no GTK; `lxtaz-lock COMMAND` runs a command once locked (suspend) | In progress |
| `session/` | `lxtaz` | "LXTaz Desktop" session next to the classic "LXDE Desktop": `lxtaz-session` runs lxsession with the LXTaz profile, the LXTaz tools autostart only there; meta package pulling every tool | In test |
| `wallpapers/` | `lxtaz-wallpapers` | SliTaz dark and light wallpapers in `/usr/share/lxtaz/wallpapers`, no dependencies: used by lxtaz-files, lxtaz-ctrl dark mode and the `/usr/share/images` links of slitaz-configs | Done |
| … | `lxtaz-…` | Future desktop tools go here | Planned |

## Conventions for new tools

- Directory: `lxtaz/<tool>/` with the same layout as `dash/`
  (`src/`, `data/`, `stuff/`, `README.md`).
- Package **and** binary share one name: `lxtaz-<tool>`
  (binary `lxtaz-<tool>`, icon `lxtaz-<tool>`, D-Bus id `org.slitaz.lxtaz.<tool>`).
- GTK3 + C preferred, no exotic dependencies (see `dash/` ≈ 700 lines, 0 deps
  beyond gtk+3/glib/X11).
- Docs in **English**; each tool README covers its own usage.
- English source strings + gettext: GUI strings via `_()`/`N_()`/`ngettext()`,
  one `po/` dir per tool (`fr.po` ships with dash), `.desktop` files carry
  inline `[fr]` translations.
- Hard renames, no compat shims: when a name changes, every reference
  (code, .desktop, wok receipt, helper, CSS, debug env var) moves with it.

## Build a tool / cook the package

```sh
# Dependencies (SliTaz)
sudo tazpkg get-install gtk+3-dev pkg-config

# Example: dash
cd dash/src && make

# SliTaz package (receipt in the wok)
sudo cook lxtaz-dash
```

## History

- Started as a single-directory project named **tazdash** (French docs).
- Renamed to **lxtaz** monorepo in September 2026: `tazdash/` → `lxtaz/dash/`,
  binary/package `tazdash` → **`lxtaz-dash`**, docs switched to English.
  No backward-compat aliases were kept (clean break).

## License

BSD (see LICENSE).
