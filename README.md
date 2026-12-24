# Cocon - the SliTaz desktop

Cocon is the desktop of SliTaz: a light GTK3 desktop built on Openbox,
with its own session, panel, dock, app menu, quick settings, file
manager, login manager and preferences. It runs as the "Cocon Desktop"
session; the classic LXDE desktop stays available in the packages.

This monorepo holds its small, fast, dependency-light **GTK3 tools**. Each
tool lives in its own directory and is packaged as `cocon-<tool>`
(receipts live in the SliTaz wok only, `cocon-<tool>/receipt`, `VERSION`
= cocon hg rev).

Source: https://hg.slitaz.org/cocon (Mercurial). A read-only git mirror
is at https://github.com/SliTazOS/cocon: pull requests there are welcome,
they are read and imported by hand into Mercurial
(`tools/pr-import.sh`).

## Origins and thanks

Cocon was born in 2026 as a handful of apps to modernize the LXDE desktop
of SliTaz, and grew, one tool at a time, into a full desktop. LXDE was
the light desktop of SliTaz for many years and Cocon keeps its spirit:
small, fast, one tool per job. Thanks to the LXDE developers, and to
Openbox, GTK and GLib, the ground Cocon stands on.

Cocon is made by the SliTaz team, it is not an LXDE project: report its
bugs on Filature (https://filature.slitaz.org/), ask questions on the
forum (https://maille.slitaz.org/).

```
cocon/
├── LICENSE             <- BSD
├── AUTHORS             <- who made Cocon
├── README.md           <- this file
├── AGENTS.md           <- notes for AI agents working on the repository
├── session/            <- cocon: "Cocon Desktop" session (cocon-session, cocon-setup) + meta package
├── panel/              <- cocon-panel: panel (windows, clock, status, notifications, tray)
├── dock/               <- cocon-dock: bottom dock, big favorite icons, autohide
├── dash/               <- cocon-dash: fullscreen app menu/launcher (Super key)
├── ctrl/               <- cocon-ctrl: quick-settings dropdown (Ctrl+Super)
├── prefs/              <- cocon-prefs: Cocon Desktop Preferences (one window for every setting)
├── files/              <- cocon-files: simple, fast file manager + desktop (icons, wallpaper)
├── dm/                 <- cocon-dm: login manager (greeter + daemon), replaces slim
├── lock/               <- cocon-lock: screen lock (Xlib + Xft, setuid root, Super+L)
├── logout/             <- cocon-logout: logout / reboot / shutdown dialog
├── su/                 <- cocon-su: run a desktop command as root (password dialog over doas or su)
├── welcome/            <- cocon-welcome: first-login welcome window
├── edit/               <- cocon-edit: text/code editor, Markdown viewer, follows agent edits
├── image/              <- cocon-image: light image viewer and editor (zoom, slideshow, rotate, crop)
├── player/             <- cocon-player: light media player (ffmpeg-lite + ALSA)
├── mon/                <- cocon-mon: system monitor (graphs + apps grouped by .desktop)
├── shot/               <- cocon-shot: screenshot (screen, window, area) + preview
├── remote/             <- cocon-remote: remote terminal and file copy over SSH (saved servers)
├── icons/              <- cocon-icons: shared cocon-* tiles in hicolor (Wi-Fi, disk, battery...)
├── wallpapers/         <- cocon-wallpapers: slitaz-dark.jpg, slitaz-light.jpg
├── doc/                <- Cocon Manual (HTML: en, fr, ko, pt, pt-br, tr)
└── tools/              <- git-mirror.sh (GitHub mirror), pr-import.sh (pull request into hg)
```

A tool directory holds `src/` (the C source and its Makefile), `po/`,
usually `data/` (.desktop files, icons, default config), sometimes
`stuff/` (helper scripts) or `tests/` (`make check`), a `README.md` and
a `CHANGELOG.md`.

## Tools

Every tool is packaged in the SliTaz wok. The `cocon` meta package
installs the session and the whole desktop; `cocon-player` is installed
apart.

| Tool | Package | What it does |
|------|---------|--------------|
| `session/` | `cocon` | "Cocon Desktop" session next to the classic "LXDE Desktop": `cocon-session` (C, replaces lxsession: environment, XSETTINGS from settings.ini, window manager, autostart, respawn), the Cocon tools autostart only there; `cocon-setup` checks and repairs the setup; meta package pulling the desktop |
| `panel/` | `cocon-panel` | Panel at the top of the screen, or at the bottom as an option: SliTaz button, desktops, window list, clock at the exact center with calendar and notification history, status block (network, Bluetooth, sound, battery), notification server, XEmbed and StatusNotifierItem tray, optional background opacity; replaces lxpanel in the Cocon session |
| `dock/` | `cocon-dock` | Bottom dock with big favorite icons, autohide (shown on empty desktop, reveal on bottom edge), favorites shared with dash via `~/.config/cocon/favorites`; sits above a bottom panel |
| `dash/` | `cocon-dash` | Fullscreen GNOME-style app menu, instant search, app grid, toggled with the **Super** key |
| `ctrl/` | `cocon-ctrl` | Quick-settings dropdown (Wi-Fi, Bluetooth, dark mode, accent color, sound, stats, session), toggled with **Ctrl+Super** |
| `prefs/` | `cocon-prefs` | Desktop preferences: one window for appearance (light/dark, accent color, wallpaper, font, cursor), panel, dock, default applications, mouse/keyboard/touchpad, Openbox windows, startup entries and login (cocon-dm); each tool keeps its own config file (spec in `prefs/README.md`); opened from the cocon-ctrl gear |
| `files/` | `cocon-files` | Simple, fast file manager: path bar, local places, grid/list, thumbnails, threaded copy/move with conflict dialog, reliable multi-selection drag and drop; `--desktop` draws the wallpaper and ~/Desktop icons (replaces `pcmanfm --desktop`) |
| `dm/` | `cocon-dm` | Login manager replacing slim: GTK3 greeter with theme colors (clock, user, password, session list, power), root daemon with shadow login, X11 and Wayland sessions, autologin once per boot |
| `lock/` | `cocon-lock` | Screen lock: black screen and a password field, the session and its windows stay open; checks the user's own password in /etc/shadow (setuid root, root dropped at once), Xlib + Xft, no GTK; `cocon-lock COMMAND` runs a command once locked (suspend) |
| `logout/` | `cocon-logout` | Logout / reboot / shutdown dialog and direct action verbs; replaces `tazbox logout` and `lxde-logout` |
| `su/` | `cocon-su` | Run a desktop command as root: a small GTK3 password dialog in front of doas (opendoas), with busybox su as a fallback; replaces the yad dialog of `tazbox su` |
| `welcome/` | `cocon-welcome` | First-login welcome window: a few big buttons to the right tools (install software, settings, install SliTaz) and to help on the web |
| `edit/` | `cocon-edit` | Light text and code editor for humans and AI agents: tabs, syntax colors from nanorc files (sh and wok receipts, C, Markdown, then nano's), a Markdown viewer with outline, tables, tasks and code blocks, open files followed live (an agent's change reloads in place, changed lines in amber, one undo step), action plugins as shell scripts with an output panel, Check / Format |
| `image/` | `cocon-image` | Light image viewer for what gdk-pixbuf loads (PNG, JPEG, animated GIF, SVG...): walks the images of a folder, zoom at the pointer, fullscreen, slideshow, move to the trash; one image in memory at a time. Edits: rotate, flip, crop, selection as a new image, pencil, color picker, undo, save as PNG or JPEG; plugins as executables called with `in.png out.png` (grayscale, invert, pixelate, resize shipped) and a `--convert` mode without window |
| `player/` | `cocon-player` | Light media player for video and sound files: decode-only FFmpeg from `ffmpeg-lite` (about 2 MB on the ISO) and ALSA, no SDL, gstreamer or pulseaudio; play/pause, seek bar, volume, fullscreen with autohidden controls, cover and title for music, drag and drop, files played in a row |
| `mon/` | `cocon-mon` | System monitor: live graphs for processor, memory, network and disks in a 2x2 grid, a Processes page with the applications grouped with their icon (Firefox and its helpers on one row), search, end process; replaces `lxtask` |
| `shot/` | `cocon-shot` | Screenshot of the whole screen, the active window or a mouse-picked area, preview to save / copy / open, script mode (`-o`, `-c`); replaces the `mtpaint -s` Print keybind |
| `remote/` | `cocon-remote` | Remote terminal and file copy over SSH: saved servers, Open Terminal (ssh), Send Files / Send Folder / Download (scp) in a terminal, password asked by ssh itself and never stored, dropbear or openssh; replaces `tazbox ssh` and scp-box |
| `icons/` | `cocon-icons` | One set of `cocon-*` tiles shared by the tools (Wi-Fi, disk, battery...), installed in hicolor so they look the same whatever the icon theme |
| `wallpapers/` | `cocon-wallpapers` | SliTaz dark and light wallpapers in `/usr/share/cocon/wallpapers`, no dependencies: used by cocon-files, cocon-ctrl dark mode and the `/usr/share/images` links of slitaz-configs |

## Conventions for new tools

- Directory: `cocon/<tool>/` with the same layout as `dash/`
  (`src/`, `po/`, `data/`, `README.md`, `CHANGELOG.md`).
- Package **and** binary share one name: `cocon-<tool>`
  (binary `cocon-<tool>`, icon `cocon-<tool>`, D-Bus id `org.slitaz.cocon.<tool>`).
- GTK3 + C preferred, a single source file where possible, no exotic
  dependencies (see `dash/`: nothing beyond gtk+3/glib/X11).
- Docs in **English**; each tool README covers its own usage.
- English source strings + gettext: GUI strings via `_()`/`N_()`/`ngettext()`,
  one `po/` dir per tool (de, es, fr, ko, tr and zh_CN today), `.desktop`
  files carry inline `[lang]` translations. A new string goes into every
  `.po`, left empty where a translator maintains the language.
- Hard renames, no compat shims: when a name changes, every reference
  (code, .desktop, wok receipt, helper, CSS, debug env var) moves with it.

## Build a tool / cook the package

```sh
# Dependencies (SliTaz)
sudo spk-add gtk+3-dev pkg-config

# Example: dash
cd dash/src && make

# SliTaz package (receipt in the wok)
sudo cook cocon-dash
```

## History

- September 2026: started as **tazdash**, a single app menu, then the
  **LXTaz** monorepo ("Modern tools from SliTaz for LXDE") with
  `lxtaz-dash`, `lxtaz-ctrl` and `lxtaz-dock`.
- November 2026: with its own session, panel, file manager and login
  manager it had become a desktop, and LXTaz was renamed **Cocon**
  (binaries, packages, ids and config paths: `lxtaz-*` -> `cocon-*`).
  No backward-compat aliases were kept (clean break).

## License

BSD (see LICENSE). Authors and contributors: see AUTHORS.
