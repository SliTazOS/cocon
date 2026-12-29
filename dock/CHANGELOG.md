# CHANGELOG — cocon-dock

## [Unreleased]
- A click outside the revealed bar hides it at once (XInput2 raw press
  and release events on the root window, no grab: the app still gets the
  click; a press and release far apart is a drag, not a click, so dropping
  a file on the bar still works). The 2.5 s hold now only applies when
  nobody clicks. A right-click menu keeps the bar up while it is open and
  hides it on dismissal.
- Fullscreen suppression covers apps that never set the EWMH state: a
  borderless window sized over the whole monitor counts as fullscreen,
  maximized windows do not. Skip-taskbar fullscreen windows (games, the
  dash) suppress the dock too, and one alone no longer reads as an empty
  desktop.
- Follow `panel.conf` `[panel] bottom=true`: the dock sits 10 px above a
  bottom panel instead of covering it; the bottom-edge reveal stays and
  the hold zone grows by the panel height. Reloaded live on config change.
- Autostart entry: `X-Cocon-Respawn=true`, cocon-session restarts the
  dock after a crash.
- LXTaz is now **Cocon**: lxtaz-dock becomes cocon-dock (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- No OpenGL: GTK 3 loaded libGL and the Mesa driver (swrast) when it
  opened the display, only to pick visuals. `GDK_GL=disable` before GTK
  init, dropped again at startup so launched apps keep GL.
- Memory: large buffers always get their own mmap
  (`mallopt(M_MMAP_THRESHOLD)`), glibc would move them into a heap that
  never shrinks: 7.2 -> 5.0 MiB at start under Xvfb.
- Default favorites moved to `/usr/share/lxtaz/favorites`, with both
  browsers (firefox-official, toile: a missing app is not shown).
  `/etc/xdg/lxtaz/favorites` is now for flavors, custom ISOs and admins:
  no package ships it, so an update never replaces it. It did: a flavor
  added its browser there and the next lxtaz-dock update wrote the
  package copy over it, the browser left the dock (forum report). The
  receipt post_install removes a leftover package copy (md5 of the old
  versions), the browser comes back.
- Preferences window removed: on/off, icon size and favorites are in
  lxtaz-prefs (page Dock), `--prefs` and the right-click Preferences run
  `lxtaz-prefs dock`. The menu entry Settings > LXTaz Dock goes too
  (Desktop Preferences has it). New runtime dep: lxtaz-prefs.
- The dock can be turned off: a switch at the top of the preferences
  writes `enabled=false` in ~/.config/lxtaz/dock.conf, the running dock
  stops and the autostarted daemon exits at once on next login. The
  preferences are now in the menu (Settings > LXTaz Dock) to turn it
  back on, which starts it right away.
- Autostart only in the LXTaz session (`OnlyShowIn=LXTaz`).
- Dock background and hover follow the GTK theme, live: the light mode
  of lxtaz-ctrl gives a light dock (the colors were dark only).
- Autostart entry skipped in GNOME, KDE, XFCE, LXQt and MATE sessions
  (NotShowIn, same list as lxtaz-files), bug #1009.
- `tazbox su CMD` favorites run through lxtaz-su when installed.
- Default favorites: lxtaz-files replaces pcmanfm.
- Default favorites: tazterm, pcmanfm, tazhelper, filature-report, the
  same on every desktop flavor. sakura stays as the fallback terminal,
  l3afpad leaves the dock.
- Default favorites: l3afpad (GTK+3 fork of Leafpad) replaces leafpad, the
  desktop has no GTK+2 left.
- Newly installed or removed apps are picked up live (GAppInfoMonitor,
  debounced): a favorite added from the dash for an app installed after
  login now shows in the dock, and the prefs candidates list sees it.
- Reveal only on the bottom edge: the 140px zone now just holds a visible
  bar. Working low on the screen (small resolutions) no longer pops the
  dock up over the active window. Reported by Nicolae Crefelean.
- Dock window type instead of normal: the bar no longer shows up now and
  then as a button in lxpanel's task list (skip-taskbar was lost across
  a remap, like sticky).
- Black bar fix: the RGBA visual is now taken only when the screen is
  composited. Stock SliTaz LXDE runs no compositor (xcompmgr autostart is
  `NotShowIn=LXDE`) and drivers without RENDER for 32-bit windows (vesa,
  fbdev — every VM, some real hardware) never paint such a window: the dock
  showed up as a plain black rectangle. XShape keeps the rounded corners.
- The bar no longer vanishes for good when the window manager unmaps it
  behind GTK's back (desktop switch, WM restart): the daemon compares the
  real X map state with what GTK believes and maps again, reapplying sticky.
- System default favorites in `/etc/xdg/lxtaz/favorites` (`data/favorites`:
  sakura, leafpad, pcmanfm), read when the user file is missing; the distro
  flavors overlay it to add their browser. Built-in fallback trimmed to the
  same three entries.
- Prefs selection persists by favorite id across rebuilds; monitor bursts
  debounced (150 ms) into a single rebuild.
- Prefs lists use classic scrollbars (overlay arrows ate [+] clicks) and
  row affordance CSS (hover/selected) — stock theme renders rows flat.
- Prefs Add: fullscreen combo replaced by a fixed-height searchable list
  with 24px icons (session cache) + per-row [+] button.
- Fast hide after launch: click arms a short bridge (600 ms) + hide-as-soon-
  as-mapped flag (200 ms poll); lingering 2.5 s hold only applies to reveal
  without click.
- Right-click menu gains a Preferences entry (`--prefs` was hidden).
- Reveal hold: revealed bar stays while the pointer is in the dock zone
  (bottom 140px) + 2.5 s grace, so icons stay clickable; click rearms it.
- No reveal over fullscreen windows (`_NET_WM_STATE_FULLSCREEN`).
- Real rounded corners without a compositor: XShape mask (row rects, the
  `gdk_cairo_region_create_from_surface` A1 route returns one full rect) +
  RGBA visual when a compositor runs. Needs `-lm`.
- Default icon size 64 → 48px (`SIZE_DEFAULT`, README + prefs follow).

## [1.0] — 2026-09-17
- First release: bottom dock, big icons (64px default, 32–96 via
  `--size`/`dock.conf`/prefs), favorites shared with lxtaz-dash
  (`~/.config/lxtaz/favorites`, live reload), EWMH autohide + bottom-edge
  reveal (pure Xlib overlay, no strut), right-click remove, drag-and-drop
  `.desktop` add, `--prefs` list + size, fr translation.
