# CHANGELOG — lxtaz-dock

## [Unreleased]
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

## [1.0] — 2026-09-17
- First release: bottom dock, big icons (64px default, 32–96 via
  `--size`/`dock.conf`/prefs), favorites shared with lxtaz-dash
  (`~/.config/lxtaz/favorites`, live reload), EWMH autohide + bottom-edge
  reveal (pure Xlib overlay, no strut), right-click remove, drag-and-drop
  `.desktop` add, `--prefs` list + size, fr translation.
