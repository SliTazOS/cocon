# AGENTS.md — lxtaz / SliTaz: notes for future sessions

This file records everything learned (often the hard way) on this SliTaz
machine + the lxtaz project. Read it before acting to avoid repeating the
same mistakes.

History: the project started as single-directory **tazdash** (French docs).
In September 2026 it was renamed to the **lxtaz** monorepo
("Modern tools from SliTaz for LXDE"): `tazdash/` → `lxtaz/dash/`,
binary/package `tazdash` → **`lxtaz-dash`**, env `TAZDASH_DEBUG` →
`LXTAZ_DASH_DEBUG`, D-Bus id → `org.slitaz.lxtaz.dash`, docs switched to
English. Clean break, no compat aliases. Old paths/names may still appear in
cook logs, wok receipts or `/tmp` leftovers — they mean this project.

## 0. Repo conventions (lxtaz monorepo)

- Layout: `lxtaz/<tool>/` (`src/`, `data/`, `stuff/`, `README.md`,
  plus `po/` once translated).
  Current tools: `dash/`, `ctrl/`. Root holds `README.md` + this file.
- Package **and** binary share one name: `lxtaz-<tool>`
  (binary, icon, `.desktop` `Icon=`, CSS root id `#lxtaz-<tool>`,
  D-Bus `org.slitaz.lxtaz.<tool>`, debug env `LXTAZ_<TOOL>_DEBUG`).
- Hard renames, no shims: when a name changes, move every reference
  (C source, Makefile, `.desktop` files, wok receipt, helper scripts, CSS,
  icon filename, debug env var).
- Docs in English. Shared machine/build/GTK knowledge lives here;
  tool READMEs cover only their own usage.
- i18n: source strings are **English**; GUI strings use gettext (`_()`,
  `N_()`, `ngettext()` via `<glib/gi18n.h>`, one domain per tool =
  package name). Each tool has `po/` (`LINGUAS` = bare codes, one per line,
  NO comments — `$(shell cat LINGUAS)` breaks on them; `POTFILES.in`,
  `Makefile` with `all/install/update-pot/check/clean`, one `.po` per lang).
  The `.pot` is generated (`make update-pot`), never committed.
  **Translations with a human translator (tr: Mehmet Akif / madanadam,
  ko: otrona) are theirs**: a new or changed string goes into their
  `.po` with an EMPTY `msgstr ""` (`msgmerge -U --no-fuzzy-matching
  <lang>.po <new .pot>`), never an agent translation, otherwise it never
  shows up as new for them (Nov 2026: "no new string in the panel").
  The English source shows until they translate it. `fr.po` is written
  by the session (pankso reviews), and so is a brand new tool's first
  `.po` only when no translator exists for that language. `.desktop`
  files use inline `[lang]` keys (`GenericName[fr]=…`). `BUILD_DEPENDS`
  gains `gettext-tools`; `genpkg_rules` runs `make -C $src/po install
  DESTDIR=$fs PREFIX=/usr`.
- No receipt in this repo: each tool's receipt lives in the SliTaz wok only
  (`lxtaz-<tool>/receipt`, `VERSION` = lxtaz hg rev). Release = bump
  `VERSION` there to the pushed rev, cook, commit, push.

## 1. The machine

- SliTaz GNU/Linux, x86_64, graphical session **live-shared on `:0.0`**
  (Openbox + LXDE/lxpanel). The agent sees the same screen as the user:
  any `lxtaz-dash --show` / test window **really covers their desktop**.
  Always `--hide` / `--quit` after a visual test.
- `tux` has `sudo NOPASSWD: ALL`. `/home/slitaz/*` is root-owned → `sudo`
  to write, `chown -R tux:users` if it must be hand-edited afterwards.
- BusyBox everywhere: `ps` without `-p`, `grep` without `-P`, flaky `pkill`.
  No `rg` installed — use `grep -r`.
- `sh` shell (ash): **`cmd1; cmd2 &` backgrounds the WHOLE list**,
  `cd dir && cmd &` backgrounds the `cd` too. Always absolute paths with `&`,
  and never mix `;`-chains with a trailing `&` (split into separate calls).
- **`pkill -f` trap**: the pattern matches the calling shell's own command
  line (e.g. `grep -E "ph-test|..."` on the same line) → shell suicide +
  output-less timeout. Use the bracket trick (`grep -E "ph-tes[t]"`) or kill
  by PID.
- No `xwininfo/xprop/xdotool`, no PIL. GUI checks = EWMH probing, local
  pixel stats, or Read a small cropped PNG of your own window (§5).
- Session D-Bus is FINE (see §6 — an old note claiming otherwise was an
  agent-shell artifact). If your shell lacks `DBUS_SESSION_BUS_ADDRESS`,
  export it from the live value (check `dbus-send --session … ListNames`).
  GApplication single-instance forwarding WORKS: `--toggle`, `--hide`,
  `--quit` from a second process return instantly. Caveat: any
  `--hide/--show/--toggle` with NO primary running spawns a persistent
  process (hidden window keeps the app alive) — only `--quit` exits via
  `g_application_quit`. For visual tests: `--show &`, screenshot, then
  kill by PID (verified via `ps` to a file + plain `grep` — any live `rm/cd`
  path containing the name self-matches, same trap family as `pkill -f`).
- Tool-call timeout kills the whole process group: a timed-out `--show &`
  call auto-cleans its background GUI. Convenient, but never rely on it —
  always verify with `ps` + `xlist` (window really gone, no images).

## 2. Tazpkg / cook (wok)

- `tazpkg get-install PKG`, `tazpkg list | grep X`, `tazpkg search X`,
  `tazpkg search-file /path/file`, `tazpkg info PKG`.
- Installed files timestamped in `/var/lib/tazpkg/installed/`:
  `ls -lt` = install history (handy to list a session).
- No `/var/log/tazpkg.log` here.
- Receipt format v2 (`PACKAGE/VERSION/CATEGORY/SHORT_DESC/DEPENDS/
  BUILD_DEPENDS/compile_rules/genpkg_rules`). Example: wok `lxtaz-dash/receipt`
  (`VERSION` = lxtaz hg rev, `WGET_URL=".../lxtaz/archive/$VERSION.tar.gz"`),
  `/home/slitaz/wok/imlib2/receipt`.
- cook strips `GenericName=` from `/usr/share/applications/*.desktop`
  but leaves `GenericName[xx]=` (sdft), so desktop-file-validate fails:
  don't ship `GenericName` in those (autostart ones are not touched).
- Cooker env: `/home/slitaz/{wok,cache,log,packages,src,xml}`.
  **`cook` requires root** → `sudo cook PKG`. Pre-seeding the tarball in
  `/home/slitaz/src/` avoids a re-download. Packages land in
  `/home/slitaz/packages/` and `cook` **auto-installs** the result.
- `cook <pkg>` directly, no `--help` (parsed as a package name).

## 3. SliTaz build pitfalls (lived through)

- `gtk+3-dev` pulls ~50 `-dev` packages. Allow time/disk.
- **libpng12 vs libpng16**: both coexist (`/usr/include/libpng12/`
  + `/usr/include/libpng16/`, `libpng-dev` + `libpng+apng-dev` co-installable).
  `pkg-config libpng` points to **1.6** once `libpng+apng-dev` is installed.
  Any recent upstream code (imlib2 ≥ 1.9: `PNG_PASS_*` macros, `png_longjmp`,
  `png_process_data_pause`) **requires libpng16**.
- After `configure`, `make` may reuse stale `.o` files built with old flags
  → targeted `make clean` before rebuild.
- X11/freetype headers come in via `gtk+3-dev` deps.

## 4. GTK3 + Openbox lessons (lxtaz-dash)

- `GtkFlowBox` **justifies every row to full width**, even with
  `homogeneous=FALSE` → stretched tiles when few items. For fixed tiles:
  `GtkGrid` + rebuild (detach/re-attach, `ref_sink` on tiles).
- **NEVER mutate a container inside `size-allocate`**: rebuilding during
  allocation wedges the layout (map 800px → fullscreen race, proven via
  `cols 6 -> 5 -> 12` debug). Pattern: `sync_cols()` (measure only) +
  rebuild via `refilter()` or `show_sync()` in post-show idle/timeout.
  `LXTAZ_DASH_DEBUG=1` logs `cols X -> Y` transitions.
- Headless GUI tests: `/tmp/clicker.c` (XTest: `clicker X Y [ms]`, needs
  `xorg-libXtst-dev`) + `xshot` + `ps` reads (e.g. clicking a Midori/Leafpad
  tile → process + hide verified). **Never `pkill -f` with the target name
  literally on the same line** (kill by PID).
- `SPLASHSCREEN`: Openbox shows it as a centered floating window and
  **ignores fullscreen**. Fullscreen overlay = `NORMAL` + `decorated(FALSE)`
  + `fullscreen()` + `skip_taskbar` + `keep_above` + `stick()`.
- Focus: clicking a category/tile steals focus → `grab_focus(search)`
  after each action, tiles with `can-focus=FALSE`.
- `GtkSearchEntry`: don't rely on `activate` alone → also a `key-press-event`
  handler on Return/KP_Enter (return TRUE to avoid doubles).
- Placeholder: **visible when entry unfocused, hidden when focused** (normal
  behavior, not a bug). Useful CSS: `entry image.left { margin-... }` to pad
  the magnifier (valid selector, parses cleanly).
- Mismatched icons → normalize: keep-ratio scale + centering on a transparent
  48×48 canvas (`icon_normalized()` in `lxtaz-dash.c`).
- at-spi warning (see §6): `NO_AT_BRIDGE=1` early in `main()`.
- gettext wiring (dash, reusable): `#include <glib/gi18n.h>` (gives `_()`,
  `N_()`, `ngettext()` bound to `GETTEXT_PACKAGE`), `-DGETTEXT_PACKAGE=…`
  `-DLOCALEDIR=…` from the Makefile + `#ifndef` fallbacks in C, `setlocale` /
  `bindtextdomain` / `bind_textdomain_codeset("UTF-8")` / `textdomain` in
  `main()`. Static label tables use `N_()` + `_(TABLE[i])` at the widget call
  so xgettext still extracts them; xgettext keywords: `--keyword=_`,
  `--keyword=N_`, `--keyword=ngettext:1,2`. `msgfmt --check` catches
  `%`-mismatches (`make check`). Live locale here is `fr_CH.UTF-8`, so FR
  `.mo` testing needs no setup; `LC_ALL=C` forces the English source strings.
- Category detection: `Settings` = "Preferences" (19 apps here!),
  `Education` = 0 apps → dropped. Detection keys are freedesktop spec values
  (`AudioVideo`, …), never translated — only the sidebar labels are.

## 8. lxtaz-ctrl lessons (Sep 2026)

- Dropdown, not fullscreen: `NORMAL` + undecorated + `keep_above` + `stick()`,
  positioned each show from the primary monitor geometry
  (`gdk_display_get_primary_monitor` + `gdk_monitor_get_geometry`, no
  hardcoded 1920). `focus-out-event` → hide; Esc → hide.
- Ctrl+Super grab: `XGrabKey` with `ControlMask|lockmods`, arm only when
  `state & ControlMask` on Super press, fire on Super release (dash pattern
  + Control condition). Proven end-to-end: `/tmp/superkey.c` (XTest
  Control+Super) → daemon log `armed → toggle → show`
  (`LXTAZ_CTRL_DEBUG=1` adds `lxtaz-ctrl-hk:` traces, kept permanently).
  Plain-Super grab (dash) and Ctrl+Super grab coexist, no conflict.
  The hotkey needs a running `--daemon` (autostart only at login);
  a `--toggle` leftover primary can't grab. Launch env needs
  `DBUS_SESSION_BUS_ADDRESS` + `DISPLAY`.
- pactl parsing: `pactl list sinks` indents properties with TAB —
  match `"\tName: "`, reset section on `"Sink #"`. `@DEFAULT_SINK@` valid
  for set-* on PA 13. Volume slider debounced 400 ms (backend syncs on
  settle); mute toggles immediately.
- Theme flip (apply.sh parity in C): deterministic string flips both ways
  for gtkrc/settings.ini/desktop.conf/openbox/panel
  (panel: `tintcolor=#222222 ↔ #1c1e22`, `fontcolor=#cfcfcf ↔ #e6e8ed`,
  `background=1 ↔ 0`, two-space indent match). Sakura colors: known
  values for both modes. Wallpaper: LXTaz Files only (files.conf), the
  one in use is saved per theme (`wallpaper-dark`, `wallpaper-mode-dark`,
  `background-dark`, same for `-light`) and restored on the way back,
  else the SliTaz default; pcmanfm configs are never touched.
  Test safely: `HOME=/tmp/stage` (copies of configs) +
  `LXTAZ_CTRL_TEST_THEME=dark|light` + `--quit` (see `ctrl/README.md`).
- lxpanel surgery rules: `lxpanelctl restart` often no-ops (silently);
  kill by PID, POLL `pidof` until dead, then relaunch WITH profile
  (`setsid lxpanel -p slitaz ...` — system autostart is `Exec=lxpanel
  -p slitaz`; bare `lxpanel` loads the wrong profile: bottom bar, no
  style, Sep 2026) — otherwise the new
  instance hits "another systray already running" and runs crippled (no
  tray). `setsid` the relaunch so it survives tool timeouts.
- lxpanel 0.10.1 `launchbar` with explicit `image`/`tooltip`/`action`
  keys fires fine (single-click trigger, proven via XTest + EWMH).
  It still logs `launchbar: desktop entry does not exist` for the `id`
  lookup (menu-cache HAS the entry) — non-fatal, ignore it. An old note
  claiming "empty black slot, parked" was superseded Sep 2026.
- SVG→PNG without rsvg-convert: `/tmp/svg2png.c` (gdk-pixbuf loader only,
  `svg2png IN.svg OUT.png SIZE`) — recipe kept in `ctrl/README.md` spirit.
- **lxpanel loads EVERY file in `panels/` as a panel.** A `.bak` left there
  spawns a ghost duplicate bar pixel-overlapping the real one: clicks and
  screenshots silently hit the wrong instance (this single trap cost hours
  of phantom "ignored config" debugging). Backups go OUTSIDE `panels/`
  (see `lxtaz-ctrl-panel-setup` `$BACKUP`). Same caution for any tool
  touching lxpanel configs.
- lxpanel 0.10.1 `menu` plugin `item` entries (with icon) work fine
  (former supported panel trigger before the launchbar fix).
- Wok audit (parallel session, Sep 2026): `cook` refuses
  `CATEGORY="X-window"` — receipts must say `x-window` (fixed in both).
  Still open per that audit: `MAINTAINER` address, `WGET_URL` hg-depot
  model,
  light theme lacking gtk-3.0 (Adwaita fallback).

## 9. lxtaz-dock lessons (Sep 2026)

- Overlay, not strut: `NORMAL` + undecorated + `keep_above` + `stick()` +
  `accept_focus(FALSE)` + `focus_on_map(FALSE)` (ctrl pattern). Openbox
  leaves placement to us; maximized windows keep their geometry.
- Centering: `gtk_widget_get_preferred_size(box)` ALREADY includes the box
  border — do not add margins again (cost a 12/16px offset). Reposition on
  `size-allocate` (move only, no layout mutation: safe, unlike rebuilds)
  because the first position runs before the real allocation.
- Frame-relative coords: `XGetWindowAttributes` x/y are usually 0,0 under
  Openbox — `XTranslateCoordinates` to root for screen coords (probe).
- EWMH busy check (pure Xlib, no wnck-dev on the mirror): `_NET_CLIENT_LIST`
  + `_NET_CURRENT_DESKTOP` + `_NET_WM_DESKTOP` (absent = sticky = counts) +
  type (absent = counts; only NORMAL/DIALOG count) + skip HIDDEN and
  SKIP_TASKBAR; exclude own XID (`gdk_x11_window_get_xid`, guard unrealized).
  Reveal: `XQueryPointer` within 4px of the primary monitor bottom, 300ms poll.
- `gtk_window_stick()` on an UNREALIZED window is lost (dock showed
  `_NET_WM_DESKTOP=2`, got unmapped on every switch): re-stick AFTER
  show/present in `dock_show()` (rev 8) → properly `0xFFFFFFFF`. Stale
  `/usr/bin` without rev 8 reproduced as "dock missing on added desktop":
  rebuild + `sudo make install` + daemon restart (kill by PID) fixed it,
  proven live via `/tmp/ewmh.c` (`setdesks`/`goto` + per-window desk dump).
- Shared favorites: `~/.config/lxtaz/favorites` (1 desktop-id/line, `#`
  comments), `GFileMonitor` on file AND parent dir (creation case), defaults
  in-memory until first write. Size: `--size` > `LXTAZ_DOCK_SIZE` >
  `dock.conf [dock] size` > 64, clamp 32-96, `g_icon_size` global (never a
  `#define`), `GKeyFile`.
- GUI tests with `&`: ALWAYS redirect the background GUI's stdout/stderr to
  a file (`>/tmp/x.log 2>&1 &`), otherwise the tool call hangs until timeout
  (open pipe) and the timeout kills the group.
- NEVER `--quit` a tool on this live session for a test: it kills the USER's
  resident daemon (Sep 17: dash Super daemon killed, Super dead until manual
  `setsid /usr/bin/lxtaz-dash --daemon` restart). Harmless liveness check:
  `dbus-send --session ... NameHasOwner string:org.slitaz.lxtaz.<tool>`
  (no window touched). Restart recipe: same `setsid ... --daemon` with
  `DISPLAY=:0.0` + session `DBUS_SESSION_BUS_ADDRESS`, verify with `ps` +
  NameHasOwner.

## 5. Screenshots / visual debug

- **Images in the session: small and few.** Reading screenshots is how
  an agent checks its own GUI work, do it. But 2 sessions died on the
  image limit (Sep 15): crop to the region that matters (`convert -crop`),
  keep it under ~800 px, a handful per session, never a full 4K capture.
- Text-only window probing (no screenshots at all): `/tmp/xlist.c` (Xlib:
  EWMH client list with geometry + FULL/HID/ABV flags), `/tmp/xgeom.c`
  (frame geometry of a window by name substring — client coords from
  EWMH are FRAME-RELATIVE, usually 0,0; walk up with XQueryTree for
  screen coords), `/tmp/clicker.c` (XTest click at X Y),
  `/tmp/superkey.c` (XTest Ctrl+Super). All need `xorg-libXtst-dev`
  (clicker/superkey) or plain X11; run with `DISPLAY=:0.0`.
- Homemade capture tools in `/tmp` (recreate after reboot — ALL /tmp
  tools and sources are lost on reboot):
  - `/tmp/xshot.c` → GDK root capture → PNG (note: may miss dock/panel
    pixels; EWMH probing above is more reliable for windows).
  - `/tmp/crop.c` → `crop IN OUT x y w h zoom` (extract an area).
- **`scrot` 1.7 from the mirror was PNG-broken** (stale imlib2 `png.so`
  loader, `undefined symbol: PNG_PASS_COL_OFFSET`, misleading `ENOENT`).
  JPG worked. **Fixed** by recooking imlib2 against libpng16
  (`/home/slitaz/wok/imlib2` receipt: `libpng+apng[-dev]`).
  If `scrot *.png` ever breaks again: `scrot` JPG first (isolates the loader),
  `strace -f -e trace=file`, `nm -D` on the loader, `probe3` (dlopen
  `RTLD_NOW` = exact replica of the imlib2 refusal).
- Other homemade tools in `/tmp` (recreate after reboot):
  - `/tmp/viewer.c` → display a file (SVG tested: librsvg present).
  - `/tmp/probe2.c`/`probe3.c` → LAZY/NOW dlopen + dump, loader diagnostics.
- Logic debug without a GUI driver: `LXTAZ_DASH_DEBUG=1` → per-category
  counts + test queries on stderr (reusable pattern).

## 6. Session D-Bus / at-spi (GTK warning) — corrected Sep 2026

- Symptom: `Couldn't connect to accessibility bus: Empty address ''`
  on **all** stock GTK3 apps (reproduced live with `/tmp/viewer`, exit 143
  via `timeout`, warning on stderr).
- The SESSION bus is fine and has been since boot: `/etc/X11/xinit/xinitrc.d/
  30-dbus` runs `dbus-launch --sh-syntax --exit-with-session` at X startup
  (PID 2741 here, ~20 names: gvfs, xfconf, udisks…). An older note claiming
  "no session bus" was an agent-shell artifact (tool shell without session
  env) — always verify with `dbus-send --session … ListNames`, and export
  `DBUS_SESSION_BUS_ADDRESS` explicitly if your shell lacks it.
- The missing piece is the ACCESSIBILITY bus: no `org.a11y.Bus` on the
  session bus because SliTaz ships only `at-spi2`/`at-spi2-atk` (libs) — no
  `at-spi2-core` (launcher/registry) on the mirror, no `orca` either. So the
  warning is unavoidable system-wide except via `NO_AT_BRIDGE=1`.
- Per-app fix (already in lxtaz-dash `main()`): `NO_AT_BRIDGE=1` before GTK
  init. System-wide fix: export it for every X session (see §7).

## 7. Useful paths

- LXDE/Openbox user: `~/.config/openbox/rc.xml` (auto backup
  `.bak-lxtaz-dash` by `stuff/lxtaz-dash-openbox-setup`), `/etc/xdg/autostart/`,
  `/usr/share/applications/` (110+ .desktop here).
- Local wok: `/home/slitaz/wok/{midori,openbox,imlib2}` (+ `taz/` = build dirs).
- Project: `/home/tux/Repos/lxtaz` (`dash/src/lxtaz-dash.c`,
  `dash/src/Makefile`, `dash/po/` (`fr.po`, `LINGUAS`, `POTFILES.in`),
  `dash/data/`, `dash/stuff/`, `dash/README.md`,
  `ctrl/` (same layout + `CHANGELOG.md`, `TODO.md`, `screenshot.png`,
  `stuff/lxpanel-batt-gray.patch`, `data/icons/hicolor/{22x22,24x24,32x32,
  48x48}/apps/` PNG fallbacks,
  `data/lxpanel-launchbar-snippet.txt`),
  `dock/` (same layout + `README.md`, `CHANGELOG.md`, no `stuff/`),
  this file).
- Installed translation (dev machine): `/usr/share/locale/fr/LC_MESSAGES/
  lxtaz-dash.mo` (built from `dash/po/fr.po`, 14 messages).
- Temp tools: all in `/tmp` (`xshot`, `crop`, `viewer`, `probe*`, `ph-test*`,
  `*.strace`, `imlib2-1.10.0/`) — **lost on reboot**.
- X startup chain: display manager is **slim** (`login_cmd exec /bin/sh -l
  ~/.xinitrc`), and `~/.xinitrc` wraps every session in
  `dbus-launch --sh-syntax --exit-with-session` — that is where the session
  bus comes from (NOT `/etc/X11/xinit/xinitrc.d/`, which is vestigial here).
  Global session env (e.g. `export NO_AT_BRIDGE=1`, added Sep 2026) belongs
  in `~/.xinitrc`; takes effect at next login.
