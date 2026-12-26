# cocon-prefs

**Cocon Desktop Preferences**: one GTK window that gathers the settings
of the Cocon tools, so nobody has to know which file holds which key.

> Status: v1 released (cocon 108, 2026-11-22); v1.1 in test: pages
> Windows and Login. Spec agreed with pankso on 2026-11-21.

```
prefs/                   <- this tool (package + binary: cocon-prefs)
├── src/cocon-prefs.c    <- the whole program (C, GTK3)
├── src/Makefile
├── data/
│   ├── cocon-prefs.desktop        <- menu entry (OnlyShowIn=Cocon)
│   └── cocon-prefs-apply.desktop  <- autostart: cocon-prefs --apply
├── po/                  <- translations (LINGUAS, POTFILES.in, Makefile, fr.po)
├── README.md            <- this file (spec + usage)
└── CHANGELOG.md
```

## Who does what

| Tool | Role | Examples |
|------|------|----------|
| `cocon-ctrl` | **state right now**, quick toggles | Wi-Fi, volume, brightness, Bluetooth, dark mode toggle |
| `cocon-prefs` | **how the desktop behaves**, per user | panel, dock, wallpaper, light/dark, default apps, mouse speed |
| `trame-gui` | **hardware and system**, root | screens, keyboard layout (console and X), network setup |

Nothing is set in two places, apart from the dark mode switch that
stays in cocon-ctrl for quick access: both run the same code (prefs
calls `cocon-ctrl --theme dark|light`). cocon-ctrl has a gear button at
the end of its Packages / System / Monitor row that opens cocon-prefs.

## Build and try

```sh
cd src && make
cd ../po && make            # .po -> .mo
./src/cocon-prefs           # or a page: appearance panel dock apps input windows startup memory login shortcuts
./src/cocon-prefs --apply   # what the login autostart runs
```

## Window

A `GtkStackSidebar` on the left, one page per topic. A page shows only
when its tool is installed (no Dock page without cocon-dock).

| Page | Settings | File | Version |
|------|----------|------|---------|
| Appearance | light/dark (through `cocon-ctrl --theme`), accent color (six dots, through `cocon-ctrl --accent`), a wallpaper per mode (image, placement, background color: the mode in use and the slot cocon-ctrl swaps in); interface font, smooth edges, hinting, subpixel order; cursor theme and size | cocon-ctrl's theme files, `files.conf [desktop]`, `gtk-3.0/settings.ini` (cocon-session publishes it live) | v1 |
| Panel | height, tray icon size, date, seconds, week numbers, window titles, windows of every desktop, notifications (on, duration) | `panel.conf` | v1 |
| Dock | on/off (starts or stops the dock), icon size, favorites: up, down, remove, add from a searchable list of apps | `dock.conf`, `favorites` (shared with the dash) | v1 |
| Applications | browser, terminal, text editor (no file manager: Cocon always opens folders in Cocon Files, `FILE_MANAGER` only serves the `file-manager` script of plain Openbox and LXDE) | `~/.config/slitaz/applications.conf` | v1 |
| Mouse and keyboard | pointer speed, left-handed, touchpad tap and natural scrolling, key repeat delay and speed, beep | lxsession `desktop.conf` (`[Mouse]`, `[Keyboard]`), touchpad: `~/.config/cocon/desktop.conf [touchpad]` | v1 |
| Windows | Openbox, hidden under Wayland: rounded corners, focus follows the mouse, number of desktops (also sent to the running WM); "More options…" runs obconf (themes) | `~/.config/openbox/rc.xml` (values edited as text) + `openbox --reconfigure` | v1.1 |
| Screen and lock | X11, with cocon-lock: screen off after N min, lock the session after N min (0 = never), lock before suspend, Lock now | `lock.conf` (`[screen] off`, `[lock] idle`, `[lock] suspend`) | v1.1 |
| Startup | autostart entries of the Cocon session, one switch each (welcome, compositor…); off = a user copy with `Hidden=true` | `~/.config/autostart` | v1 |
| Memory | read-only: PSS of each running `cocon-*` tool of this desktop (user's processes on this display, no X server, no root), total and share of the RAM; refreshed every 2 s while shown | `/proc/<pid>/smaps_rollup` (read) | v1.2 |
| Login (root) | cocon-dm automatic login: user and session; "Save" through cocon-su (see below) | `/etc/cocon/dm.conf` | v1.1 |
| Shortcuts | the most used ones, read-only (Super, Ctrl+Super, Alt+Tab, Print, desktops, wheel); an Openbox one only while rc.xml has it | `~/.config/openbox/rc.xml` (read) | v1.1 |

Keyboard **layout** stays in trame-gui (console and X, system-wide); the
Mouse and keyboard page only holds per-user feel. Pointer acceleration
and key repeat reuse the keys of the LXDE `desktop.conf`
(`[Mouse] AccFactor/AccThreshold/LeftHanded`, `[Keyboard] Delay/Interval`),
so both sessions share them: lxsession applies them in LXDE,
`cocon-prefs --apply` at the Cocon login; prefs also applies them at once
(Xlib, like lxinput). Touchpad
tap and natural scrolling have no lxsession key: `synclient` (synaptics
driver, the one Xorg picks on SliTaz), applied at login by
`cocon-prefs --apply` (autostart, `OnlyShowIn=Cocon`) and only once the
user set them here: an untouched touchpad keeps the Xorg setup. The
switches show what the driver does now until then. The page has no
Touchpad section without synclient or a touchpad.

No separate Desktop page: cocon-files has no desktop option besides the
wallpaper, which sits in Appearance.

`cocon-prefs <page>` opens on a page: `cocon-dock --prefs` runs
`cocon-prefs dock`, the panel right-click "Panel Preferences" runs
`cocon-prefs panel`.

## Rules

1. **Each tool keeps its own file.** No super-file: prefs writes
   `panel.conf`, `dock.conf`… Files stay hand-editable, packages stay
   independent. The tools already reload their file live (GFileMonitor):
   no "Apply" button, a change shows at once.
2. **Write only the keys changed.** GKeyFile load, set, save: comments
   and unknown keys are kept. A first user file starts as a copy of
   `/etc/xdg/cocon/<file>` when there is one, so an ISO or a flavor keeps
   its own defaults. ("Reset" per page: later, if asked.)
3. **One shared file, `~/.config/cocon/desktop.conf`**, for desktop
   settings with no tool of their own: the touchpad for now. Dark mode
   and the accent color come from the GTK theme (every tool reads the
   theme's selected color), so they need no key.
4. **No option for the sake of it.** An option enters prefs when a real
   user asks for it; fine-grained ones stay in the files, documented in
   each tool's README.
5. Classic Cocon: one C file, GTK3, GKeyFile, single instance
   (`org.slitaz.cocon.prefs`), French translation, target ≈ 1500 lines.

## LXDE tools out of the Cocon menu

Their `.desktop` gets `Cocon;` in `NotShowIn` in their wok receipt (the
freedesktop way; the Dash and every XDG menu already honor it through
`g_app_info_should_show`). The LXDE session keeps them.

```sh
# genpkg_rules, after the copy (adds the key when the entry has none)
d=$fs/usr/share/applications/obconf.desktop
grep -q '^NotShowIn=' $d && sed -i 's/^NotShowIn=/NotShowIn=Cocon;/' $d ||
	echo 'NotShowIn=Cocon;' >> $d
```

All of them leave the menu together, with prefs v1: a setting is never
out of reach between two releases.

| LXDE tool | Replaced by | Hidden in Cocon |
|-----------|-------------|-----------------|
| lxrandr | trame-gui (screens) | prefs v1 |
| lxsession-default-apps | prefs, Applications | prefs v1 |
| lxinput | prefs, Mouse and keyboard | prefs v1 |
| lxappearance | prefs, Appearance (theme and icons follow the light/dark mode) | prefs v1, no "More options…" button since cocon-session |
| lxsession-edit | prefs, Startup | prefs v1 |
| obconf | — | **kept**: Openbox themes and the full window manager setup stay there; the prefs Windows page only holds a few common options and offers "More options…" |

Other apps (gpicview, leafpad…) are not concerned: only the LXDE
configuration tools leave the Cocon menu.

## Notes

- Applications: one entry per command; when several `.desktop` run the
  same command (Firefox, its private and safe modes), the one without
  options is listed. A value set by hand that no `.desktop` provides is
  kept and shown as is. Only the first `KEY=` line of
  `applications.conf` is rewritten (the `which … ||` fallbacks stay).
- Startup: "Add an application" writes `~/.config/autostart/<id>.desktop`
  (Name, Comment, Icon of the app, Exec without `%U`-style field codes,
  `OnlyShowIn=Cocon;`, `X-Cocon-Prefs=true`); only entries with that mark
  have a [-], which deletes the file. Entries of the system or set by
  hand keep the switch alone.
- Startup: the desktop's own entries (panel, files desktop, ctrl, dash
  and dock daemons, `--apply`) are not listed. Off writes a user copy
  with `Hidden=true`; on removes that copy when it only hid a system
  entry, so system updates of the entry reach the user again.

- Windows: rc.xml is edited as text, not parsed: the value of the first
  `<tag>` inside the first `<section>` changes (`theme/cornerRadius`,
  `focus/followMouse`, `desktops/number`), a missing tag is added before
  `</section>`, everything else stays byte for byte. Rounded corners off
  is `cornerRadius` 0; on gives back the last radius (4 by default).
- Shortcuts: a fixed short list (the most used, pankso's
  pick), read-only. An Openbox entry is shown only when its binding is
  still in rc.xml (`key="A-Tab"`…, mouse ones inside their `<context>`),
  so a changed rc.xml never shows a wrong key. No shortcut editor: rc.xml
  stays the place.
- Login: `/etc/cocon/dm.conf` is root's, the one place prefs writes as
  root, so this page is the exception to "no Apply button". The combos
  edit `autologin-user` and `autologin-session` (session ids
  `x11/<file>` or `wayland/<file>` like the greeter, bare names already
  in the file are matched the same way; an empty session is
  "Last session used", what cocon-dm then logs in to). No `default-session`
  row: it only serves a first login, the greeter then preselects the
  last session, and whoever opens prefs has logged in already and "Save" runs `cocon-su cocon-prefs --dm-set KEY=VALUE…` with
  the keys changed. The root side needs no display, refuses any other
  key, values outside `[A-Za-z0-9._/-]` and an autologin user under uid
  1000, and writes the file in place (comments and other keys kept).
  Prefs run as root writes it directly.

## Later

- Wayland (tisse): the Windows page is Openbox only, hidden there or
  replaced by a tisse page.
