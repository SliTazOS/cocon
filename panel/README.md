# cocon-panel

Top **panel** of the Cocon desktop: replaces `lxpanel -p slitaz` in the
Cocon session (the classic LXDE session keeps lxpanel). No plugins, no
config dialog: three fixed zones, a short text config, and every click
opens an existing Cocon tool. The panel **shows state**, the tools act.

> Status: **v1** (2026-11-21): panel per monitor with strut,
> dash button, desktop dots, window list, centered clock, calendar popup,
> status block (network, Bluetooth, sound, battery), notifications with
> history and Do Not Disturb, XEmbed tray, StatusNotifierItem tray
> (2026-11-25). Package `cocon-panel`, started
> by the Cocon session in place of lxpanel.
> Decisions below were agreed with pankso on 2026-11-20.

```
panel/                   <- this tool (package + binary: cocon-panel)
├── src/
│   ├── cocon-panel.c    <- the whole program (C, 0 exotic deps)
│   └── Makefile
├── po/                  <- translations (LINGUAS, POTFILES.in, Makefile, fr.po)
├── README.md            <- this file (spec + usage)
└── CHANGELOG.md
```

## Build and try

```sh
cd src && make
cd ../po && make            # .po -> .mo
# under the Cocon session it replaces a running lxpanel by itself:
./src/cocon-panel &
./src/cocon-panel --reload  # re-read panel.conf (also automatic)
./src/cocon-panel --quit
COCON_PANEL_DEBUG=1 ./src/cocon-panel   # trace window list syncs
```

```
┌──────────────────────────────────────────────────────────────────────────────┐
│ [S] ●○○  [▣ Firefox] [▣ Term] [▣ Files]    Thu 20 Nov 14:32    ⋯ ▂▄▆ 🔊 🔋82% │
└──────────────────────────────────────────────────────────────────────────────┘
  start: dash, desktops, windows        center: clock (fixed)    end: tray + status
```

## Decisions

| Topic | Choice |
|-------|--------|
| Position | Top by default, bottom with `bottom=true` in `[panel]`, full width. The dock stays at the bottom (mobile habit), above the panel when it is at the bottom. |
| Screens | One panel on every monitor, same content (window list filtered per monitor: later, if needed). |
| Window list | In the panel (the dock hides when a window is open, so it can't be the task switcher). The dock stays a launcher. |
| Notifications | In v1: the panel owns `org.freedesktop.Notifications`. |
| Display server | v1 X11 (Openbox). The X11 code is kept behind a small backend so a Wayland backend (tisse: wlr-layer-shell + wlr-foreign-toplevel, both already there) can follow. |

## Layout

A `GtkBox` with `gtk_box_set_center_widget()`: the clock stays at the exact
screen center whatever the width of the sides. With `right=true` in `[clock]`
it goes to the right end instead, after the status block. The window list is the only
elastic part: titles ellipsize first, then buttons shrink to icon only, they
never push the clock.

### Start

- **SliTaz button**: runs `cocon-dash` (toggle). Replaces the left launchbar.
- **Desktops**: one dot per desktop, current one filled, click to switch,
  scroll anywhere on the start zone to switch. Hidden when there is only
  one desktop.
- **Windows** of the current desktop (EWMH `_NET_CLIENT_LIST`, skipping
  `_NET_WM_STATE_SKIP_TASKBAR`, docks and desktops):
  - icon (`_NET_WM_ICON`, else the `.desktop` icon from `WM_CLASS`) + title,
  - active window highlighted, urgent window (`_NET_WM_STATE_DEMANDS_ATTENTION`)
    pulses in the accent color,
  - left click: activate, or minimize if already active,
  - middle click: close (`_NET_CLOSE_WINDOW`),
  - right click: short menu (Minimize, Maximize, Move to desktop N, Close),
  - group windows of one app into one button with a count when space runs
    out; clicking a group opens a small list.

### Center

- **Clock**: time, optional short date. 24h/12h from the locale unless
  forced. Updated at the minute boundary (or second if `seconds=1`).
- **Click → popover** under the clock:
  - month calendar: today marked, week numbers optional, arrows and scroll to
    change month, click on the title goes back to today,
  - **notification history** next to it (newest first, click to run the
    default action, × to dismiss, "Clear all"),
  - **Do Not Disturb** switch (popups muted, history still filled, critical
    ones still shown).
  Closes on focus-out, Escape or a second click on the clock.

### End

- **Tray**, one box for both protocols, on the primary monitor's panel:
  - XEmbed system tray (`_NET_SYSTEM_TRAY_S<n>`, `GtkSocket`): GTK
    `GtkStatusIcon` apps and old X11 tools.
  - StatusNotifierItem: the panel is `org.kde.StatusNotifierWatcher` and
    its host. Qt, Electron and libayatana-appindicator apps switch to it as
    soon as a watcher is on the bus. Icon name or ARGB pixmap, attention
    icon, `Passive` items hidden, tooltip. Left click `Activate` (the menu
    when `ItemIsMenu` or when the app has no Activate), middle
    `SecondaryActivate`, right the `com.canonical.dbusmenu` menu (fetched
    at each click, nothing kept in sync), wheel `Scroll`. Another watcher
    already on the bus keeps it: the panel waits in the queue.
- **Status block**, one button, click opens `cocon-ctrl` anchored under it:
  - **Network**: icon follows the interface that carries the default route
    (`/proc/net/route`), so the eth ↔ wlan switch is always right.
    Wi-Fi shows signal bars (4 levels, `/proc/net/wireless`), wired a plug,
    nothing up an "offline" icon. Tooltip: interface, ESSID or "Wired",
    IPv4.
  - **Sound**: volume icon (muted / low / mid / high). Scroll = ±5 %,
    middle click = mute, a small level bubble shows the change. Same
    backend as cocon-ctrl (pactl, else amixer on the ctrl.conf control).
  - **Battery**: cocon-icons battery glyph + percent, charging bolt, hidden
    without `BAT*`. Alerts and the 3 % halt stay in the cocon-ctrl daemon.
  - **Bluetooth**: shown only when powered.
- **Updates**: a small dot when `spk-up --check` has packages to offer
  (`/var/lib/tazpkg/packages.up` non-empty), watched live with GFileMonitor.
  Click opens `spk-gui` through `cocon-su` (or `tazbox su`). The panel does
  not poll the network or need root; the file is refreshed by `spk-up --check`
  / `spk-gui`.
- Removes the right launchbar and the cocon-ctrl launchbar button.

## Notifications

Implements the freedesktop Notifications spec 1.2 on the session bus
(`org.freedesktop.Notifications`, `/org/freedesktop/Notifications`):

- `GetCapabilities`: `body`, `body-markup` (subset: b, i, u, a stripped),
  `actions`, `icon-static`, `persistence`.
- `Notify`, `CloseNotification`, `GetServerInformation`; signals
  `NotificationClosed`, `ActionInvoked`.
- Popups top-right under the panel on the primary monitor, 3 visible max
  (older ones go to history), app icon + summary + body + action buttons.
  No icon or an unknown one: `cocon-notification` (cocon-icons), else
  the theme `dialog-information`, else none (never GTK "image missing").
- Popups and the calendar window have rounded corners (X Shape, no
  compositor), radius from the Openbox `cornerRadius` (cocon-prefs
  Windows switch), square when it is 0.
- Timeout: the app's value, else 5 s; `urgency=critical` stays until
  dismissed (cocon-ctrl battery alerts rely on it). Hover pauses the timeout.
- `replaces_id` updates a popup in place (volume, battery).
- History in memory only (last 20), not saved across sessions.
- If the name is already owned (mate-notification-daemon started first),
  the panel logs it and runs without notifications: no fight over the bus.

## Config

`~/.config/cocon/panel.conf`, else `/etc/xdg/cocon/panel.conf`, reloaded
live (`GFileMonitor`), GKeyFile format like the other tools (comments on
their own line: GKeyFile has no trailing comments). Defaults:

```ini
[panel]
# 24 to 48 pixels
height=30
# background opacity, 0 = wallpaper only, 100 = opaque
opacity=100
# false = top of the screen, true = bottom
bottom=false

[tray]
# StatusNotifier icon size: pixels, or percent of the panel height
# (18px default; clamped to 16..height-6)
icon-size=18px

[clock]
# short date before the time
date=true
seconds=false
# strftime override, empty = locale (24h unless the locale says 12h)
format=
# week numbers in the calendar
weeks=false
# clock at the right end, false = exact center
right=false

[windows]
# false = icons only
titles=true
all-desktops=false

[notify]
enabled=true
timeout=5
```

With `opacity` below 100, icons and text stay opaque. When a compositor
runs (xcompmgr/picom), the panel uses an RGBA visual and CSS alpha, so
windows moved behind the panel show through (and the tray advertises the
panel visual for legacy XEmbed icons). Without a compositor the background
is blended with the root wallpaper pixmap (`_XROOTPMAP_ID`, published by
`cocon-files --desktop`); wallpaper changes are followed live, and starting
or stopping a compositor switches modes at once. At opacity 100 the panel
uses the plain opaque background path.

`[tray] icon-size` applies to StatusNotifier icons. It accepts pixels or a
percentage of the panel height and is clamped to 16..height-6. Legacy XEmbed
icons keep their 20px socket and 16px client image.

Dates go through glibc `strftime`, not `g_date_time_format`: glibc 2.20
has no standalone month names, GLib then falls back to its own catalogs
(not shipped) and mixes English months with localized days. The first day
of the week comes from the locale (`first_weekday`); glibc 2.20's `fr_CH`
lacks it, so it starts on Sunday there (locale data bug, not the panel's).

Colors follow the GTK theme (dark/light via cocon-ctrl) plus the SliTaz
accent, like the other tools.

## Not in the panel (on purpose)

CPU/memory graphs (cocon-mon), app menu (cocon-dash), launchers (dock),
weather, plugins, several panels, a config dialog.

## Later (v2)

- **Removable media**: icon when a USB key is mounted, Open / Eject.
- **Keyboard layout** code, only when several layouts are set.
- **Wayland backend** for tisse (gtk-layer-shell must be packaged first).

## Technique

- C + GTK3, one file `src/cocon-panel.c`, target ≈ 2000 lines, deps
  gtk+3/glib/X11 + alsa-lib (mixer events, in core), gio for D-Bus.
- X11: `_NET_WM_WINDOW_TYPE_DOCK`, `_NET_WM_STRUT_PARTIAL` so maximized
  windows stop under it; window list and desktops driven by `PropertyNotify`
  on the root and client windows (no polling).
- Status: 2 s poll of `/proc` and `/sys`, cheap reads, no fork (ESSID
  through iwgetid on hover only). Sound: with PulseAudio, `pactl subscribe`
  for the session and `pactl info` + `list sinks` on each sink event, the
  changes through `pactl` (PulseAudio keeps its own mute: unmuting the card
  mixer does not reach it); without it, ALSA mixer events.
- Single instance (`GApplication`, id `org.slitaz.cocon.panel`),
  `--quit`, `--reload`.
- Session: the autostart entry `cocon-panel.desktop` (package `cocon`,
  `OnlyShowIn=Cocon`) runs `cocon-panel`; it ran `lxpanel -p slitaz`
  before. In the Cocon session the panel stops a running lxpanel
  (`lxpanelctl exit`), so an open session switches with `cocon-panel &`
  without logging out; the LXDE session keeps its lxpanel. When another
  tray holds `_NET_SYSTEM_TRAY_S<n>`, the panel watches its manager
  window and takes the selection when it goes away.
