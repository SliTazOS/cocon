# cocon-prefs — CHANGELOG

## Unreleased (2026-12-21)

- Panel page: "Tray icon size" row for `panel.conf` `[tray] icon-size`,
  in pixels or percent of the panel height.
- Panel page: "At the bottom" switch for `panel.conf` `[panel] bottom`
  and "Opacity" spin for `[panel] opacity`.

## Unreleased (2026-11-29)

- Appearance: Accent row under Mode, six dots (SliTaz orange, blue,
  green, purple, burgundy, slate) running `cocon-ctrl --accent`; the dot
  in use follows the theme name. Wallpaper sections moved up, right
  under Style.
- Appearance: Fonts (interface font, smooth edges, hinting, subpixel
  order) and Cursor (theme, size) sections, written to
  `gtk-3.0/settings.ini`: cocon-session publishes them live. The
  "More options…" button (lxappearance) is gone; theme and icons stay
  with the light/dark mode.
- LXTaz is now **Cocon**: lxtaz-prefs becomes cocon-prefs (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Screen and lock page (X11, when lxtaz-lock is installed): screen off
  delay, session lock delay, lock before suspend, Lock now
  (`lock.conf`, applied at once by lxtaz-lock-watch). Super+L in the
  Shortcuts page.

- Panel page: "On the right" switch for the clock (`[clock] right` in
  panel.conf, default off = centered).

## Unreleased (2026-11-25)

- Memory page (after Startup): what each running LXTaz tool of this
  desktop costs, in PSS (shared memory split between the processes that
  map it, so the rows add up), and the total with its share of the RAM.
  Only the user's own `lxtaz-*` processes on this display (another
  session of the same user is not counted), no X server, prefs itself
  left out. Read every 2 s while the page is on screen, rows rebuilt
  only when a tool starts or stops. `lxtaz-prefs memory` opens on it.

## Unreleased (2026-11-22)

- Dock favorites read like the dock: user, `/etc/xdg/lxtaz` (flavor),
  `/usr/share/lxtaz` (package).
- Shortcuts page (last, help rather than a setting): read-only, the most used ones as
  key caps (Super, Ctrl+Super, Alt+Tab, Alt+F4, Super+D, Print,
  Super+F1…F4, Ctrl+Alt+arrows, wheel on the desktop, Alt+wheel on a
  window). Each Openbox one shows only while rc.xml has it; Super and
  Ctrl+Super when lxtaz-dash and lxtaz-ctrl are installed. Shift, Print
  and Wheel are translated (Maj, Impr. écran, Molette).
  Below: "Super is the key with the Windows logo", the one thing a new
  user cannot guess, and "More help" opening lxtaz-welcome (handbook,
  forum, report a problem).
- Login: the Session row says what a session is (the desktop it opens).
- Startup: "Add an application" (search + [+], the dock favorites
  picker, now shared). The entry is a user autostart file with
  `OnlyShowIn=LXTaz;`, Exec without field codes and `X-LXTaz-Prefs=true`;
  only those get a [-] that deletes them. Switches stay lined up.
- `Keywords=` in the .desktop (English, French, Turkish): wallpaper,
  mouse, autologin… find prefs in the Dash search.
- Appearance: a wallpaper per mode, "Dark mode" and "Light mode"
  sections (the one in use is marked). The mode in use writes the live
  `[desktop]` keys of files.conf and its slot (`wallpaper-dark`…), the
  other mode only its slot, all three keys together so lxtaz-ctrl takes
  it on the next switch. LXTaz Files "Desktop Background" opens this
  page (its own dialog is gone).
- Own icon `lxtaz-prefs`: SliTaz orange gear with a white hub on the
  dark tile of dash/ctrl/mon (was `preferences-desktop`), SVG + PNG
  22/24/32/48.
- Windows page (Openbox, hidden under Wayland): rounded corners,
  focus follows the mouse, number of desktops, "More options…" runs
  obconf. `~/.config/openbox/rc.xml` is edited as text (only the value
  changes, comments stay; a first copy comes from
  `/etc/xdg/openbox/rc.xml`), then `openbox --reconfigure`. The number
  of desktops also goes to the running window manager
  (`_NET_NUMBER_OF_DESKTOPS`): rc.xml only counts it at start.
- Login page (lxtaz-dm installed): automatic login user and session.
  `/etc/lxtaz/dm.conf` belongs to root: "Save" runs
  `lxtaz-su lxtaz-prefs --dm-set KEY=VALUE…`, one password for the whole
  change. As root prefs takes only those two keys, plain values, never
  root as the autologin user. A note shows when lxtaz-dm is not the
  login manager in `/etc/rcS.conf`. No default session row: it only
  counts for a first login (the greeter then preselects the last
  session), and whoever opens prefs has logged in already. The session
  combo is greyed while the user is "Nobody"; empty is "Last session
  used" (lxtaz-dm r111 logs in to it).
- Mouse and keyboard: the slider words sit beside the slider ("Slow
  [---o---] Fast", lined up from row to row) instead of GTK marks
  hanging under the trough ends. No Beep switch: the X bell rings only
  through a PC speaker (pcspkr), absent here and on most machines.

## 108 (2026-11-22)

- Spec agreed with pankso (README.md): one window gathering the desktop
  settings, each tool keeps its own file, lxtaz-ctrl = state now,
  lxtaz-prefs = how the desktop behaves, trame-gui = hardware.
- Phase 1: sidebar window, pages Appearance (light/dark through
  `lxtaz-ctrl --theme`, wallpaper, placement, background color,
  lxappearance for the rest), Panel, Dock (favorites still in
  `lxtaz-dock --prefs`), Applications (`applications.conf`), Mouse and
  keyboard (lxsession keys, applied live; synaptics touchpad tap and
  natural scrolling), Startup (autostart switches, `Hidden=true` copies).
  `lxtaz-prefs <page>`, `--apply` at login. French translation.
- Tested under Xvfb with a throwaway HOME: every page, writes of
  panel.conf, applications.conf and an autostart copy, theme switch.
- Dock page holds the favorites: up, down, remove per row, a searchable
  list of installed apps to add (same file and filter as the dock and
  the dash, live reload both ways). `lxtaz-dock --prefs` opens this page.
  The "Show the dock" switch starts or stops the running dock (it only
  read the key at login).
- More room: window 960×700 (was 780×560), capped to the work area and
  centered, wider margins and sidebar.
- Applications: no File manager row. LXTaz always opens folders in LXTaz
  Files; `FILE_MANAGER` only serves the `file-manager` script of plain
  Openbox and LXDE, the row suggested a choice that changed nothing.
- Dock page: a note says the favorites are shared with the Dash.
  lxtaz-dock no longer has its own preferences window.
- Files written in place: an atomic rename (g_file_set_contents) reached
  lxtaz-panel and lxtaz-dock as RENAMED, which they ignore, so panel
  changes only showed after a new login. Tested with the released panel.
