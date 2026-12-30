# CHANGELOG — cocon-dash

## [Unreleased]
- The daemon restarts itself after a package upgrade: it kept the old
  binary until logout, so an update seemed to do nothing. It waits until
  the dash is hidden and keeps its pid.
- The selected application is highlighted and the arrow keys move the
  selection; Enter opens it, not always the first one. The focus stays in
  the search field, Left and Right move the text cursor unless it is at
  the end of the text.
- The app grid opens straight at its final layout. The window was shown
  at its last or default size (800x600) and made fullscreen afterwards,
  so the first frames showed fewer columns and the tiles jumped when the
  idle and 300 ms catch-up rebuilt the grid. It now takes the size and
  position of the monitor under the pointer before it is shown, and the
  columns are set right after gtk_widget_show_all(), before the first
  frame. The catch-up stays for window managers that give another size.
- Documentation category, last in the sidebar: the pocket guide and the
  tool manuals (spk-doc, tazinst-doc...) were only under All and search.
- Autostart entry: `X-Cocon-Respawn=true`, cocon-session restarts the
  dash after a crash.
- LXTaz is now **Cocon**: lxtaz-dash becomes cocon-dash (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- No OpenGL: GTK 3 loaded libGL and the Mesa driver (swrast) when it
  opened the display, only to pick visuals. `GDK_GL=disable` before GTK
  init, dropped again at startup so launched apps keep GL: 9.8 -> 7.2 MiB
  under Xvfb with Openbox.
- Favorites: after the user file and `/etc/xdg/lxtaz/favorites`, the
  package default `/usr/share/lxtaz/favorites`; built-in list with both
  browsers.
- Search reads `Keywords=` in the user language too (the localized list
  via g_desktop_app_info_get_keywords): French and Turkish keywords of
  mon, shot, prefs were never matched. GenericName localized, the
  returned strings freed.
- `lxtaz-dash-symbolic`: the grid alone, flat, for lxtaz-panel (text
  color + accent); the tiled `lxtaz-dash` stays the app icon.
- Shut down button: the lxtaz-shutdown tile of lxtaz-icons.
- Autostart only in the LXTaz session (`OnlyShowIn=LXTaz`).
- Overlay background, text and hover follow the GTK theme, live: the
  light mode of lxtaz-ctrl gives a light dash (the colors were dark only).
- Autostart entry skipped in GNOME, KDE, XFCE, LXQt and MATE sessions
  (NotShowIn, same list as lxtaz-files), bug #1009.
- `tazbox su CMD` entries (Packages button, spk-gui and trame-gui tiles)
  run through lxtaz-su when installed.
- Built-in favorites fallback: lxtaz-files replaces pcmanfm.
- Built-in favorites fallback: tazterm, pcmanfm, tazhelper,
  filature-report (same list as lxtaz-dock).
- Reload no longer leaves blank cells or missing icons: tiles rebuilt
  after an apps change were only shown when they matched the current
  filter (category, or the previous search) at reopen.
- Built-in favorites fallback: l3afpad replaces leafpad (same list as
  lxtaz-dock).
- Newly installed or removed apps show up without a relogin: the daemon
  watches GIO's app list (GAppInfoMonitor) and reloads the grid on the
  next open.
- Background click closes on release, not on press: the release fell
  through to the lxpanel launcher under the pointer and reopened the dash
  (open/close loop when clicking twice on the panel button). The
  scrollbar no longer counts as background.
- Tile drag shows the app icon instead of GTK's blank square.
- Tile names on two lines, then ellipsis: wrap was set but GTK3 keeps a
  single line without gtk_label_set_lines(), most names were cut
  ("Configuration d'...").
- Top bar: flat icon buttons right of the search, centered by a same-width
  spacer on the left. Packages opens spk-gui.desktop, the power icon opens
  the lxtaz-logout choice; each hidden when its .desktop is missing.
- No matching app: `Search "<text>" in packages…` in the empty grid (and
  on Enter) runs `spk-gui <text>` as the user, argv without a shell.
  fr: Paquets / Déconnexion, redémarrage ou arrêt / Chercher « %s » dans
  les paquets….
- Favorites fall back to the system default `/etc/xdg/lxtaz/favorites`
  (shipped by lxtaz-dock) when the user file is missing.
- Favorites shared with lxtaz-dock (`~/.config/lxtaz/favorites`, live
  reload): `Favorites` sidebar entry, right-click add/remove on tiles,
  tiles are drag sources for the dock. fr: Favoris/Ajouter/Retirer.
- Super hotkey observed with XRecord instead of XGrabKey (see README).
- Icon redrawn for panel sizes: 2×2 grid with diagonal SliTaz-orange/white
  tiles on the dark tile shared with lxtaz-ctrl (white = ctrl knobs); the
  magnifier was unreadable at 22-24 px. PNG 22/24/32/48 fallbacks
  regenerated from the SVG (receipt, Makefile).
