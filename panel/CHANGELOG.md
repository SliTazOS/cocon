# cocon-panel — CHANGELOG

## Unreleased (2026-12-26)

- Updates indicator: a small dot in the status area when `spk-up --check`
  reported upgradable packages (`/var/lib/tazpkg/packages.up` non-empty),
  watched live with GFileMonitor; click runs `spk-gui` through `cocon-su`
  (or `tazbox su`). The panel does not poll the network or need root; the
  file is refreshed by `spk-up --check` / `spk-gui`.

## Unreleased (2026-12-21)

- A click on the battery icon opens `cocon-ctrl`, and with the clock on the
  right a click on its notification dot opens the calendar: both did
  nothing.
- No status tooltip while `cocon-ctrl` is open: it covered quick settings
  and repeated what they show.
- StatusNotifier tray icon size: `[tray] icon-size=18px` (pixels or percent
  of the panel height, clamped to 16..height-6). Legacy XEmbed icons keep
  their 20px socket.
- Optional bottom placement: `bottom=true` in `[panel]` moves the panel
  to the bottom edge (strut, calendar, notification popups and menus follow).
- Panel background opacity: `opacity=0..100` in `[panel]` (default 100)
  blends the background with the root wallpaper pixmap without needing a
  compositor; icons and text stay opaque, wallpaper changes follow live.
  With a compositor running, an RGBA visual + CSS alpha lets windows behind
  the panel show through; compositor changes switch live. Opacity 100 keeps
  the plain opaque `gdk_window_set_background_rgba` path (no image surface)
  and legacy XEmbed tray icons get the tray visual matching the panel.
- `cocon-ctrl` opens above the panel and `cocon-dock` sits above it when
  it sits at the bottom; the `cocon-prefs` Panel page has the "At the
  bottom" switch.

## Unreleased (2026-11-20)

- Clock: follows a change of time zone (`/etc/localtime`) at the next
  tick, no restart. Not when the session has `TZ` set.
- Window buttons all the same width, the widest title's (16 characters
  at most), equal shares when short of room.
- LXTaz is now **Cocon**: lxtaz-panel becomes cocon-panel (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Spec agreed with pankso (README.md): three fixed zones, panel on top
  and dock at the bottom, one panel per monitor, window list in the panel,
  notifications in v1, X11 first with a Wayland (tisse) backend in mind.
- Skeleton: DOCK window per monitor with `_NET_WM_STRUT_PARTIAL`, SliTaz
  button (`lxtaz-dash --toggle`), desktop dots (click, scroll on the start
  zone), window list driven by PropertyNotify (activate, minimize on click
  when active, middle click closes, right-click menu: minimize, maximize,
  move to desktop, close; urgent and minimized styles), clock at the exact
  center (`gtk_box_set_center_widget`), calendar popup (month grid, locale
  first weekday, optional week numbers, arrows / scroll / keys, title goes
  back to today), quick-settings button (`lxtaz-ctrl --toggle`).
- `panel.conf` reloaded live, colors follow the GTK theme, French
  translation.
- Tested under Xvfb + Openbox: strut (maximized windows stop under the
  panel), minimize/restore, close, desktop switch, calendar, menu.

## Unreleased (2026-11-21)

- 8 px gap between the screen edges and the side zones.
- Status block replaces the quick-settings button, one click opens
  `lxtaz-ctrl --toggle`: network icon from the default route (wired, Wi-Fi
  with 4 signal levels from `/proc/net/wireless`, offline), Bluetooth when
  powered (adapter, not rfkill-blocked, bluetoothd running: trame's rule),
  sound (ALSA mixer events on "default", ctrl.conf control, else Master,
  else PCM; scroll ±5 %, middle click mutes), battery (10 levels, charging,
  red under 15 %). Adwaita symbolic icons (gtk+3 dependency). Tooltip:
  ESSID (iwgetid, on hover only), IPv4, volume, battery. New dep: alsa-lib.
- lxtaz-ctrl icon at the end of the status block.
- Battery drawn with cairo, horizontal (no icon theme has one): fill at the
  exact percent, accent color + bolt when charging, red when low.
  `LXTAZ_PANEL_TEST_BAT=PCT[c]` fakes the level for tests.
- Tooltip rebuilt: one row per device (icon, bold title, detail line:
  ESSID, signal, IPv4 / volume / battery state) and a hint for the
  click, scroll and middle click actions. ESSID cached 10 s.
- Notifications: org.freedesktop.Notifications 1.2 server (GetCapabilities:
  body, body-markup, actions, icon-static, persistence), owned without
  replacing anyone (queued if another daemon has it). Popups top-right of
  the primary monitor, 3 max (the oldest goes to the history), newest on
  top: icon (image-data, image-path, app_icon, desktop-entry), app name
  (hidden for notify-send), summary, body (b/i/u markup, links and images
  stripped), action buttons, click = default action, hover pauses the
  timeout, critical stays with a red edge, replaces_id updates in place.
- Clock popup: notification history (last 20, time, click = default
  action, × and Clear), Do Not Disturb switch (popups muted except
  critical); open popups go to the history when it opens. Clock marks: a
  muted bell left when DND is on, an accent dot right for unseen
  notifications, always allocated so the clock never moves.
- Calendar days a bit larger.
- System tray (XEmbed, freedesktop System Tray 0.3): owns
  `_NET_SYSTEM_TRAY_S<n>` unless another tray has it, icons in GtkSockets
  on the primary monitor's panel, left of the status block, ParentRelative
  over the panel background, `_NET_SYSTEM_TRAY_COLORS` from the text
  color; a rebuild drops and retakes the selection so clients dock again.
  Balloon messages ignored. Tested under Xvfb with GtkStatusIcon clients:
  dock, click, re-dock after `--reload`, removal.
- Clock without bold (date and time read as one centered block).
- Window buttons: titles up to 16 characters (was 22), still shrinking
  when many windows are open.
- Corner pixels at the top of the panel came from the Openbox rounded
  corners patch, fixed there (wok openbox: no rounding for dock and desktop
  windows).
- Switch from lxpanel: in the LXTaz session a running lxpanel is stopped
  (`lxpanelctl exit`) at startup, the LXDE session keeps its own. The tray
  takes the selection when the other tray's manager window is destroyed.
  Package `lxtaz-panel`; the session autostart runs it.
- Sound through PulseAudio when it runs, like lxtaz-ctrl: a middle-click
  unmute on the card mixer did not reach PulseAudio, the sink stayed muted
  and lxtaz-ctrl showed "Muted". `pactl subscribe` follows the default
  sink, scroll and mute go through `pactl`; ALSA mixer without PulseAudio.

## Unreleased (2026-11-22)

- Right-click on the panel (outside the window buttons): "Panel
  Preferences" opens `lxtaz-prefs panel`. Tray checked again under Xvfb:
  GtkStatusIcon and yad icons dock, a click reaches the client.
- Turkish translation (madanadam).

## Unreleased (2026-11-22, later)

- Flat dash and ctrl icons: `lxtaz-dash-symbolic` and
  `lxtaz-ctrl-symbolic` (shipped by lxtaz-dash and lxtaz-ctrl), no tile,
  so the glyph fills the 20 px instead of about 11. Loaded as symbolic:
  plain parts in the panel text color, `class="warning"` parts in the
  theme accent, readable on dark and light panels, reloaded on theme and
  icon theme changes. Falls back to the tiled icon when absent.
- Fix: the flat icon list kept the images of a destroyed panel (every
  panel.conf change rebuilds it), the next reload crashed the panel.

## Unreleased (2026-11-22, notifications)

- A notification without an icon (`notify-send` without `-i`, scripts)
  or with an unknown one showed GTK's red "image missing": the fallback
  `preferences-system-notifications` exists in none of the SliTaz icon
  themes. Now `lxtaz-notification` (new lxtaz-icons tile, orange bell),
  else `dialog-information`, else no icon.
- Rounded corners on the calendar / notification history window and the
  notification popups, like the other windows. The popups are not
  managed by Openbox, and its 4 px cut of the calendar frame sliced the
  1 px border (it looked square): both are shaped by the panel (X Shape,
  no compositor) with the CSS border on the same radius, twice the
  Openbox `cornerRadius` (6 to 16 px). Square when the lxtaz-prefs
  "Rounded corners" switch is off; read again at each show.

## Unreleased (2026-11-25, StatusNotifierItem)

- StatusNotifierItem tray next to XEmbed: the panel owns
  `org.kde.StatusNotifierWatcher` (waits in the D-Bus queue if another
  watcher has it) and is its host. Items registered by bus name (KDE, Qt,
  Electron) or by object path (libayatana-appindicator) show in the tray
  box: icon name (with `IconThemePath`) or ARGB pixmap, attention icon
  when `NeedsAttention`, hidden when `Passive`, tooltip from `ToolTip`
  (markup stripped) else `Title`, refreshed on the item's signals. Left
  click `Activate` (the menu when `ItemIsMenu` or when the app has no
  Activate, most appindicator apps), middle `SecondaryActivate`, right
  the menu (else `ContextMenu`), wheel `Scroll`. Menus: `com.canonical.dbusmenu`
  layout fetched at each click (labels with mnemonics, separators,
  check and radio items, submenus, disabled and hidden items), clicks
  sent back as `Event clicked`. Items leave when their bus name goes away.
  Qt, Electron and appindicator apps move from XEmbed to SNI once a
  watcher is there. Tested under Xvfb with a GDBus test item of both
  registration styles.
- Memory: large buffers always get their own mmap
  (`mallopt(M_MMAP_THRESHOLD)`), glibc would move them into a heap that
  never shrinks: 7.0 -> 5.0 MiB at start under Xvfb.

## Unreleased (2026-11-26)

- No OpenGL: GTK 3 loaded libGL and the Mesa driver (swrast) when it
  opened the display, only to pick visuals. `GDK_GL=disable` before GTK
  init, dropped again at startup so launched apps keep GL.

## Unreleased (2026-11-29)

- Clock position (user request): `right=true` in `[clock]` moves the clock
  to the right end, after the status block; default stays the exact
  center. Switch in lxtaz-prefs (Panel > Clock > On the right), live.
  The calendar popup opens under the clock, kept on the monitor. On the
  right, the Do Not Disturb and unseen marks are hidden when off (not just
  transparent) and the padding is smaller: no empty space around the time.
- Fix: panel at 100% CPU after any right-click menu (panel or window
  button) on i486. The menu was destroyed from an idle source with
  `gtk_widget_destroy` cast to `GSourceFunc`: it returns void, the source
  read garbage as its return value and ran forever (0 by chance on
  x86_64). Now a real `gboolean` callback. Reproduced in a VM on the
  i486 core ISO of 2026-11-27 (user report).
