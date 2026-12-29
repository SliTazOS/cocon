# CHANGELOG — cocon-ctrl

All notable changes to `lxtaz-ctrl` (package + binary).

## [Unreleased]
- Battery: any system battery is found, not only `BAT0` (some laptops have
  `BAT1`: no battery shown, no low battery alert), and the level is 100 % at
  most (some laptops report 101 or 102 % when full).
- Position follows `panel.conf`: with `[panel] bottom=true` the popup opens
  above the bottom panel instead of under a top panel.
- Accent color: `--accent #rrggbb|default`, saved in `ctrl.conf`
  (`[theme] accent`). Another accent than the SliTaz orange is a copy of
  the system theme in `~/.themes/SliTaz-Dark-<rrggbb>` (or Light) with
  the accent replaced in GTK2, GTK3 and Openbox; the new theme name makes
  running GTK apps reload it, Openbox follows on `--reconfigure`.
  `warning_color` keeps the orange; white text on a dark accent, a lighter
  ink for Openbox glyphs on the dark theme. Copies of other accents are
  removed; the dark mode test matches the theme name as a prefix.
- Dark mode switch: `cocon-session --reload` (Cocon) before
  `lxsession -r` (LXDE). Autostart entry: `X-Cocon-Respawn=true`,
  cocon-session restarts the daemon after a crash.
- LXTaz is now **Cocon**: lxtaz-ctrl becomes cocon-ctrl (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- cocon-ctrl-helper: `mount DEV [USER]` and `umount DEV` for the USB
  drives of cocon-files. DEV is a block name from `/sys/class/block`,
  never a path, USB only; mount in `/media/USER/LABEL` (root's
  `/media/USER`), `nosuid,nodev`, `uid=,gid=,umask=022` on vfat, exfat,
  ntfs (ntfs3, else ntfs-3g), a short list of other file systems (ext*,
  btrfs, xfs, f2fs, iso9660, udf, hfsplus, squashfs). USER comes from
  doas (`DOAS_USER`), the argument only without doas.
- lxtaz-ctrl-helper: `suspend` (trame power suspend) and `can-suspend`
  (no side effect) for the Suspend button of lxtaz-logout.
- Lock button: a square lxtaz-lock tile at the start of the session
  row; hides the dropdown, then runs lxtaz-lock. Only shown when
  lxtaz-lock is installed.
- The preferences gear moves to the start of the apps row: both
  squares in one column on the left.
- Wi-Fi switch (#1082): the switch going back to off after the network
  list opens is now done from `g_idle_add()`, once GTK is done with the
  click. Done inside the `notify::active` handler, it came back as a real
  "off" and ran `network.sh stop` on a fresh live boot. Switching off
  while Wi-Fi is not up now does nothing (`network.sh stop` took every
  interface down).
- No OpenGL: GTK 3 loaded libGL and the Mesa driver (swrast) when it
  opened the display, only to pick visuals. `GDK_GL=disable` before GTK
  init, dropped again at startup so launched apps keep GL (2.2 MiB of
  Mesa in the running session).
- Wi-Fi switch with no network chosen yet (`WIFI_ESSID="any"` or empty
  in network.conf, as on a fresh live boot): opens the network list
  (`trame-gui wifi`) instead of starting network.sh, which associated
  with nothing and left `WIFI="yes"` behind a switch back on off.
- The preferences gear shows the lxtaz-prefs icon (was the theme's
  generic emblem-system).
- `lxtaz-ctrl-symbolic`: the two sliders alone, flat, for lxtaz-panel
  (text color + accent); the tiled `lxtaz-ctrl` stays the app icon (menu,
  Dash).
- `--theme dark|light` switches the mode from the command line, same
  code as the switch (lxtaz-prefs Appearance uses it). A gear button at
  the end of the Packages / System / Monitor row opens lxtaz-prefs when
  it is installed.
- Low battery: first alert at 15 % instead of 10 %, and both alerts stay
  on screen until closed or back on AC (they used to expire unseen). At
  3 % the daemon shuts the system down cleanly through
  `lxtaz-logout halt` (5 s dialog, Escape cancels) instead of letting
  the battery cut out; with `LXTAZ_CTRL_TEST_BAT` it runs `--dry-run`.
- Dark/light switch keeps one wallpaper per theme: the one in use is
  saved in files.conf (`wallpaper-dark`, `wallpaper-light`, with mode
  and background) and comes back when the user returns to that theme;
  the SliTaz default is only used when nothing was saved or the image
  is gone. Applying the same theme again leaves the wallpaper alone.
- Dark mode no longer touches pcmanfm: no `pcmanfm --set-wallpaper`,
  no rewrite of its desktop configs; the desktop is LXTaz Files.
- Sound without PulseAudio: the slider no longer drives Master only. A
  flat selector after the volume picks the ALSA control (shown when
  the card has several outputs, saved in ~/.config/lxtaz/ctrl.conf);
  cards without Master fall back to PCM.
  Fixes AC97 cards where only PCM sets the level, bug #1060.
- Monitor button next to Packages and System: opens lxtaz-mon (graphs
  and processes), hidden when it is not installed.
- Row icons (Wi-Fi, Bluetooth, dark mode, sound, brightness) and the low
  battery alert use the shared lxtaz-icons tiles, the same as trame-gui;
  the moon/sun PNGs and the pixel-scan icon normalization are gone.
- Autostart only in the LXTaz session (`OnlyShowIn=LXTaz`).
- Low battery alert from the daemon: a system notification at 10 %,
  an urgent one at 5 % (battery checked every minute, closed and
  re-armed on AC). Test with `LXTAZ_CTRL_TEST_BAT=PCT`.
- Autostart entry skipped in GNOME, KDE, XFCE, LXQt and MATE sessions
  (NotShowIn, same list as lxtaz-files), bug #1009.
- Dark/light wallpapers are the lxtaz ones, shipped by lxtaz-files in
  /usr/share/lxtaz/wallpapers (`slitaz-dark.jpg`, `slitaz-light.jpg`);
  light mode no longer needs slitaz-background.jpg.
- "Networks..." opens the Wi-Fi page of trame-gui (as root, through
  lxtaz-su) instead of wifi-box, gone from the menu.
- Dark mode switch shows the right state on a fresh account: with no
  ~/.config/gtk-3.0/settings.ini yet, the theme in use is read from GTK
  (lxsession xsettings or the system default) instead of assuming light.
- The panel itself follows dark/light mode: background, text, tiles and
  separators use the GTK theme colors instead of a fixed dark panel
  (light mode showed light buttons on a dark window).
- Dark/light mode switches the Openbox theme again without a user
  rc.xml (none in /etc/skel): the system one is copied first.
- No more sudo (absent from the ISOs): Wi-Fi and Bluetooth switches run
  `tazbox su lxtaz-ctrl-helper ...`, a small root helper taking plain
  words (tazbox su flattens its arguments). Brightness has no root fallback any
  more, the group video udev rule covers it.
- Dark mode drives LXTaz Files (rewrites `[desktop]` in its files.conf,
  the desktop redraws) instead of `pcmanfm --set-wallpaper`, which only
  showed "Desktop manager is not active"; pcmanfm is still used when
  lxtaz-files is not installed. TazTerm follows (theme `slitaz` /
  `slitaz-light`, new windows).
- alsamixer opens through the `terminal` wrapper.
- The helper goes through lxtaz-su when installed (doas nopass rule: no
  password for admins), tazbox su otherwise.
- Bluetooth « Devices… » opens trame-gui on its Bluetooth page as root
  (`lxtaz-su trame-gui bluetooth`, needs trame-gui with page argument),
  no terminal any more.
- Sound row works without PulseAudio: amixer fallback on Master (core
  flavors ship ALSA only, the row showed no value and a dead slider).
  No card at all (or PulseAudio auto_null sink): "No sound device",
  slider and mixer button greyed out. Reported by Nicolae Crefelean.
- Sound and brightness rows: one icon (the sound one is the mixer
  button), "Title  NN%" on one line, slider under it to the right edge.
  Suggested by Nicolae Crefelean.
- Fix a crash at startup when /proc/net/route is empty (no route
  table yet, lo down): the route scan read past the line array.
- Brightness row: slider on sysfs backlight (any driver; several devices
  -> firmware > platform > raw like gnome-settings-daemon), written via
  sudo, debounced, 5% floor. Hidden without backlight (desktop, VM).
- Packages / System buttons above the session row: launch the stock
  `spk-gui.desktop` / `trame-gui.desktop` entries (`tazbox su ...`), each
  hidden when not installed.
- Hardware-aware rows: Wi-Fi row hidden without a Wi-Fi interface (found
  in sysfs, no more hardcoded `wlan0`); Bluetooth row hidden only without
  a chip: a USB chip (class e0/01/01) whose driver is kept out at boot
  shows the row off, and the switch loads it (`trame bluetooth power on`,
  needs trame with on-demand driver loading). Devices… only when on.
  Battery box hide now sticks (show_all used to bring hidden boxes back).
- Stat tiles: Battery · Network · Memory. Network shows the IPv4 of the
  default route interface (Wi-Fi or wired), link in the tooltip
  (`wlan0 · ESSID · 82%`, `eth0 · Wired · 1 Gb/s`), or `Offline`; it no
  longer repeats the Wi-Fi row. Memory (used/total from /proc/meminfo)
  replaces Volume, which repeated the Sound row. Values ellipsize so the
  panel keeps its width.
- Dark mode row: hand-drawn moon/sun PNGs (`lxtaz-ctrl-dark/light`, theme
  SVGs mangle under librsvg 2.40) + one-line state blurb under the label.
- Row icons normalized by content (28px in a 32px box): theme icons ship
  mixed intrinsic padding (wifi dense, moon sparse), so the speaker used
  to dwarf the moon.
- Session buttons now call `lxtaz-logout exit|reboot|halt` (GTK3, 5 s
  confirm) instead of `tazbox logout` (yad/GTK2, direct). DEPENDS gains
  `lxtaz-logout`.
- Fix: desktop.conf sNet/ThemeName and sNet/IconThemeName were re-appended
  at the end of the file, i.e. in the last section, so lxsession's xsettings
  never changed (XSETTINGS kept the login theme: every GTK app and lxpanel
  stayed on the dark icons in light mode). Keys are now rewritten inside
  [GTK], stray copies dropped.
- Theme switch: reload order is now lxsession -r, 1 s, openbox, lxpanel, so
  the panel restarts with the new icon theme already published.
- Bluetooth: live switch via `trame bluetooth` (`status --json` for state,
  `sudo … power on/off` for the toggle). Shows the controller address when
  on; switch frozen 12 s while the backend settles (bluetoothd takes ~10 s).
  Without trame: display-only from kernel rfkill. Proven round-trip
  (hci0 soft-blocked → UP RUNNING → back).
- Bluetooth row gains a « Devices… » button (like Wi-Fi « Networks… »):
  opens `sudo trame-tui` in the terminal for scan/pair/connect (needs root).
- Bluetooth freeze lifts early once the backend reports the wanted state,
  so the address shows up within seconds instead of after the full 12 s.
- Polish: stock theme slider (16px in a 20px trough) left stray orange
  pixels past the knob on ON toggles. Switches now use a full-bleed
  22px slider + 1px ring, knob flush right when ON
  (`switch:checked slider { margin-right: 0 }`) — verified by screenshot
  pixel stats (clean run 1836..1884, no specks after).
- Polish 2: ON knob looked smaller than OFF (dark knob lost in the orange
  trough). Checked slider is now 24px full-height with 2px left margin:
  orange shows only as the left track, knob spans the full trough height
  (verified: no orange at knob x over the whole trough height).
- Polish 3: mixer button looked bigger than the 32px row icons (raised
  frame + padding). Now flat with a fixed 24px glyph (measured 23px vs
  30px row icon).
- Icon redrawn for panel sizes (22-24 px): thick tracks filled in SliTaz
  orange from the left, big white knobs with an orange ring; PNG fallbacks
  regenerated from the SVG.
- Sound: slider now unmutes (`set-sink-mute 0` before `set-sink-volume`,
  one `sh -c` line) + optimistic icon/label and 500 ms resync. Before, a
  muted sink stayed silent whatever the slider showed (PA keeps mute
  independent from volume).
- Sound button now opens `alsamixer` in the configured terminal (`TERMINAL`
  from `~/.config/slitaz/applications.conf`, else system
  `applications.conf`, else sakura, xterm fallback) — deliberately NOT
  via the `terminal` wrapper: it forces `sakura --sync`, which current
  sakura rejects ("Unknown option --sync", fatal), so the stock
  `alsamixer.desktop` entry itself opens nothing (slitaz-tools bug,
  out of scope). Right-click toggles mute.
  Tooltip: "Open mixer (right-click: mute)".
- Fix: `run_async()` goes through g_shell_parse_argv, not a shell, so the
  `2>/dev/null` / `|| true` tails were passed as *arguments*: pactl rejected
  every mute/volume call ("You have to specify a sink name/index and a mute
  action"), wifi-box, tazbox logout and pcmanfm --set-wallpaper got junk
  arguments. Redirections removed (stderr lands in the daemon log).
- Hotkey: Ctrl+Super is now *observed* with XRecord (libXtst) instead of
  grabbed with XGrabKey; nothing is grabbed any more, so Openbox keeps every
  Ctrl+Super+key binding. New deps: xorg-libXtst (+ -dev to build).
- Fix: `on_mute_clicked` / `on_dark_toggled` scheduled `on_poll` (which
  returns CONTINUE) and leaked one permanent timer per click; they now use a
  one-shot wrapper.
- Theme switch: light target is the new `SliTaz-Light` / `SliTaz-Light-Icons`
  (slitaz-configs r330-331). Both modes write known values for sakura and the
  pcmanfm desktop text (the snapshot/restore scheme could not work when the
  system already boots dark); panel colors and battery bar flipped pairwise;
  dark wallpaper taken from /usr/share/images/slitaz-dark.jpg when packaged,
  ~/.themes copy as fallback. rc.xml classic `SliTaz` also maps to dark.
- `LXTAZ_CTRL_TEST_THEME` staging no longer runs pcmanfm/openbox/lxsession/
  lxpanelctl (they hit the live session whatever $HOME says).
- `bt_tools()`: compute the result before g_free.
- 1-click lxpanel trigger: far-right `launchbar` Button with explicit
  `image=lxtaz-ctrl`, `tooltip`, `action=lxtaz-ctrl --toggle` (replaces the
  v1 2-click user-menu item). Proven via XTest click + EWMH `xlist`.
  Helper `stuff/lxtaz-ctrl-panel-setup` installs this form;
  `data/lxpanel-launchbar-snippet.txt` is the reference block.
  Live backup: `~/.config/lxpanel/slitaz/panel.bak-lxtaz-ctrl-1click`.
- lxpanel MUST be relaunched with its profile:
  `setsid lxpanel -p slitaz ...` (system autostart is `Exec=lxpanel
  -p slitaz`). Bare `lxpanel` loads the wrong profile (bottom bar h=24,
  no style); correct is top h=26. (`lxpanelctl restart` no-ops;
  kill-by-PID + poll `pidof` + single-instance check.)
- Daemon Ctrl+Super: hotkey needs a running `lxtaz-ctrl --daemon`
  (a `--toggle` leftover primary can't grab the combo; autostart only
  applies at next login). Launch env needs `DBUS_SESSION_BUS_ADDRESS` +
  `DISPLAY`; form:
  `setsid /usr/bin/lxtaz-ctrl --daemon >/tmp/ctrl-d2.log 2>&1 </dev/null`
  (never pass the log path as an argument). If the hotkey dies, check
  `ps` for the daemon first — the user closes the window themselves
  sometimes. Debug daemon (`LXTAZ_CTRL_DEBUG=1`) logs `armed → toggle →
  show`.
- Dark-mode icon: home-made 32x32 crescent PNG
  (`data/icons/hicolor/32x32/apps/lxtaz-ctrl-dark.png`, cairo-generated,
  light gray + dark outline, visible on both themes), used as
  `lxtaz-ctrl-dark`. Reason: no moon/night icon in SliTaz themes, and
  `weather-clear-night` only exists as an Adwaita `-symbolic` SVG
  (unresolvable → broken-image glitch). Other row icons verified as
  SliTaz PNGs (network-wireless, bluetooth, audio-volume-high).
- Battery applet gray: stock lxpanel-0.10.1 `batt` honors
  `ChargingColor1/2` + `DischargingColor1/2` config keys — all four set
  to `#cfcfcf`/`#b5b5b5` in the live panel Config, no rebuild.
  Red-when-low (<20%) still needs code: `stuff/lxpanel-batt-gray.patch`
  (wok `cook lxpanel` TODO).
- BUGFIX: theme writers appended +1 blank line per apply (`g_strsplit`
  trailing-empty token re-emitted with `\n`). Fixed in all 6 loops
  (`file_ensure_key`, GTK2 rewrite, desktop.conf, pcmanfm wallpaper,
  sakura, pcmanfm colors) by skipping the trailing empty token.
- `ctrl/screenshot.png`: 643x397 crop of the live window for social posts.

## [1.0] — 2026-09-15
- Dropdown quick-settings panel (Wi-Fi, Bluetooth placeholder, dark mode,
  sound, stats, session), toggled with Ctrl+Super.
- Single-instance via GtkApplication (`--toggle/--show/--hide/--quit`,
  `--daemon` + XGrabKey Ctrl+Super).
- Backends: stock SliTaz commands async (ifconfig/network.sh, pactl,
  tazbox logout, sysfs BAT0). Volume slider debounced 400 ms.
- Theme flip with apply.sh parity in C (GTK2/GTK3, icons, lxsession,
  Openbox, panel colors, wallpaper if exists, sakura/pcmanfm snapshot
  in `~/.cache/lxtaz-ctrl/`).
- gettext: English sources + `po/fr.po` (25 messages), `.desktop` inline
  `[fr]`, `receipt` with `gettext-tools` + `po install`.
- Panel helper `stuff/lxtaz-ctrl-panel-setup` (backup outside `panels/`,
  kill-by-PID + poll + setsid relaunch).
