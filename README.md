# Cocon — the SliTaz desktop

Cocon is the desktop of SliTaz: a light GTK3 desktop built on Openbox and
lxsession, with its own panel, dock, app menu, quick settings, file
manager, login manager and preferences. It runs as the "Cocon Desktop"
session, next to the classic "LXDE Desktop" that stays untouched.

This monorepo holds its small, fast, dependency-light **GTK3 tools**. Each
tool lives in its own directory and is packaged as `cocon-<tool>`
(receipts live in the SliTaz wok only, `cocon-<tool>/receipt`, `VERSION`
= cocon hg rev).

## Origins and thanks

Cocon was born in 2026 as a handful of apps to modernize the LXDE desktop
of SliTaz, and grew, one tool at a time, into a full desktop. It owes a
lot to the projects it stands on:

- **LXDE**: for many years the light desktop of SliTaz. Cocon keeps its
  spirit (small, fast, one tool per job) and still runs on its parts:
  lxsession starts the session, lxappearance and the LXDE session itself
  stay available. The `LX` in the name is a nod to it.
- **Openbox**: the window manager underneath, with obconf for its themes.
- **GTK** and **GLib**, which every tool is written with.

Cocon is **not an LXDE project**: it is made by the SliTaz team, and its
bugs belong to SliTaz (https://bugs.slitaz.org, forum.slitaz.org), not to
LXDE or LXQt. Many thanks to the LXDE and Openbox developers for the
ground we build on.

```
cocon/
├── LICENSE             <- BSD
├── README.md           <- this file
├── dash/               <- cocon-dash: fullscreen app menu/launcher (Super key)
├── ctrl/               <- cocon-ctrl: quick-settings dropdown (Ctrl+Super)
│   ├── CHANGELOG.md    <- change log
│   ├── TODO.md         <- active task list
│   ├── screenshot.png  <- live window crop
│   ├── src/
│   │   ├── cocon-ctrl.c
│   │   └── Makefile
│   ├── po/             <- LINGUAS, POTFILES.in, Makefile, fr.po
│   ├── data/
│   │   ├── cocon-ctrl.desktop
│   │   ├── cocon-ctrl-daemon.desktop
│   │   ├── lxpanel-launchbar-snippet.txt
│   │   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/cocon-ctrl.{svg,png}
│   └── stuff/
│       ├── cocon-ctrl-panel-setup   <- adds the panel button, restarts lxpanel
│       └── lxpanel-batt-gray.patch  <- batt colors (needs wok cook for red-low)
├── dock/               <- cocon-dock: bottom dock, big favorite icons, autohide
│   ├── src/cocon-dock.c, po/fr.po, data/*.desktop, data/icons/…
│   └── README.md, CHANGELOG.md (same layout as dash/)
├── dm/                 <- cocon-dm: login manager (greeter + daemon), replaces slim
│   ├── src/cocon-dm.c, po/fr.po, data/dm.conf, stuff/cocon-dm.init
│   └── README.md, CHANGELOG.md
├── files/              <- cocon-files: simple, fast file manager + desktop (icons, wallpaper)
│   ├── src/cocon-files.c, po/fr.po, data/cocon-files.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── shot/               <- cocon-shot: screenshot (screen, window, area) + preview
│   ├── src/cocon-shot.c, po/fr.po, data/cocon-shot.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── remote/             <- cocon-remote: remote terminal and file copy over SSH (saved servers)
│   ├── src/cocon-remote.c, po/fr.po, data/cocon-remote.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── edit/               <- cocon-edit: text/code editor, Markdown viewer, follows agent edits
│   ├── src/cocon-edit.c, po/fr.po, data/{syntax,tools}/, data/cocon-edit.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── mon/                <- cocon-mon: system monitor (graphs + apps grouped by .desktop)
│   ├── src/cocon-mon.c, po/fr.po, data/cocon-mon.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── player/             <- cocon-player: light media player (ffmpeg-lite + ALSA)
│   ├── src/cocon-player.c, po/fr.po, data/cocon-player.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── image/              <- cocon-image: light image viewer and editor (zoom, slideshow, rotate, crop)
│   ├── src/cocon-image.c, po/fr.po, data/plugins/, data/cocon-image.desktop, data/icons/…
│   └── README.md, CHANGELOG.md
├── panel/              <- cocon-panel: top panel (windows, clock, status, notifications, tray)
├── prefs/              <- cocon-prefs: Cocon Desktop Preferences (one window for every setting)
├── lock/               <- cocon-lock: screen lock (Xlib + Xft, setuid root, Super+L)
├── icons/              <- cocon-icons: shared cocon-* tiles in hicolor (Wi-Fi, disk, battery...)
├── session/            <- cocon: "Cocon Desktop" session (cocon-session) + meta package
└── wallpapers/         <- cocon-wallpapers: slitaz-dark.jpg, slitaz-light.jpg
```

## Tools

| Tool | Package | What it does | Status |
|------|---------|--------------|--------|
| `dash/` | `cocon-dash` | Fullscreen GNOME-style app menu, instant search, app grid, toggled with the **Super** key | Done, shipped |
| `ctrl/` | `cocon-ctrl` | Quick-settings dropdown (Wi-Fi, Bluetooth, dark mode, sound, stats, session), toggled with **Ctrl+Super** | Done, v1 (1-click launchbar trigger, batt gray via config; see `ctrl/TODO.md` for the rest) |
| `dock/` | `cocon-dock` | Bottom dock with big favorite icons, autohide (shown on empty desktop, reveal on bottom edge), favorites shared with dash via `~/.config/cocon/favorites` | Done, v1 |
| `files/` | `cocon-files` | Simple, fast file manager: path bar, local places, grid/list, thumbnails, threaded copy/move with conflict dialog, reliable multi-selection drag and drop; `--desktop` draws the wallpaper and ~/Desktop icons (replaces `pcmanfm --desktop`) | In test |
| `dm/` | `cocon-dm` | Login manager replacing slim: GTK3 greeter with theme colors (clock, user, password, session list, power), root daemon with shadow login, X11 and Wayland sessions, autologin once per boot | In test |
| `shot/` | `cocon-shot` | Screenshot of the whole screen, the active window or a mouse-picked area, preview to save / copy / open, script mode (`-o`, `-c`); replaces the `mtpaint -s` Print keybind | In test |
| `remote/` | `cocon-remote` | Remote terminal and file copy over SSH: saved servers, Open Terminal (ssh), Send Files / Send Folder / Download (scp) in a terminal, password asked by ssh itself and never stored, dropbear or openssh; replaces `tazbox ssh` and scp-box | In test |
| `edit/` | `cocon-edit` | Light text and code editor for humans and AI agents: tabs, syntax colors from nanorc files (sh and wok receipts, C, Markdown, then nano's), a Markdown viewer with outline, tables, tasks and code blocks, open files followed live (an agent's change reloads in place, changed lines in amber, one undo step), action plugins as shell scripts with an output panel, Check / Format | In test |
| `mon/` | `cocon-mon` | System monitor: live graphs for processor, memory, network and disks in a 2x2 grid, a Processes page with the applications grouped with their icon (Firefox and its helpers on one row), search, end process; replaces `lxtask` | In test |
| `player/` | `cocon-player` | Light media player for video and sound files: decode-only FFmpeg from `ffmpeg-lite` (about 2 MB on the ISO) and ALSA, no SDL, gstreamer or pulseaudio; play/pause, seek bar, volume, fullscreen with autohidden controls, cover and title for music, drag and drop, files played in a row | In test |
| `image/` | `cocon-image` | Light image viewer for what gdk-pixbuf loads (PNG, JPEG, animated GIF, SVG...): walks the images of a folder, zoom at the pointer, fullscreen, slideshow, move to the trash; one image in memory at a time. Edits: rotate, flip, crop, selection as a new image, pencil, color picker, undo, save as PNG or JPEG; plugins as executables called with `in.png out.png` (grayscale, invert, pixelate, resize shipped) and a `--convert` mode without window | Milestone 4, not released |
| `panel/` | `cocon-panel` | Top panel: SliTaz button, desktops, window list, clock at the exact center with calendar and notification history, status block (network, Bluetooth, sound, battery), notification server, XEmbed tray; replaces lxpanel in the Cocon session | In test |
| `prefs/` | `cocon-prefs` | Desktop preferences: one window for appearance (light/dark, wallpaper), panel, dock, default applications, mouse/keyboard/touchpad, Openbox windows, startup entries and login (cocon-dm); each tool keeps its own config file (spec in `prefs/README.md`); opened from the cocon-ctrl gear | In test |
| `lock/` | `cocon-lock` | Screen lock: black screen and a password field, the session and its windows stay open; checks the user's own password in /etc/shadow (setuid root, root dropped at once), Xlib + Xft, no GTK; `cocon-lock COMMAND` runs a command once locked (suspend) | In progress |
| `session/` | `cocon` | "Cocon Desktop" session next to the classic "LXDE Desktop": `cocon-session` runs lxsession with the Cocon profile, the Cocon tools autostart only there; meta package pulling every tool | In test |
| `wallpapers/` | `cocon-wallpapers` | SliTaz dark and light wallpapers in `/usr/share/cocon/wallpapers`, no dependencies: used by cocon-files, cocon-ctrl dark mode and the `/usr/share/images` links of slitaz-configs | Done |
| … | `cocon-…` | Future desktop tools go here | Planned |

## Conventions for new tools

- Directory: `cocon/<tool>/` with the same layout as `dash/`
  (`src/`, `data/`, `stuff/`, `README.md`).
- Package **and** binary share one name: `cocon-<tool>`
  (binary `cocon-<tool>`, icon `cocon-<tool>`, D-Bus id `org.slitaz.cocon.<tool>`).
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
sudo cook cocon-dash
```

## History

- Started as a single-directory project named **tazdash** (French docs).
- Renamed to **cocon** monorepo in September 2026: `tazdash/` → `cocon/dash/`,
  binary/package `tazdash` → **`cocon-dash`**, docs switched to English.
  No backward-compat aliases were kept (clean break).

## License

BSD (see LICENSE).
