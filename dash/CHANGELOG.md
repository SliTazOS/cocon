# CHANGELOG — lxtaz-dash

## [Unreleased]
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
