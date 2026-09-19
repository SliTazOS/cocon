# CHANGELOG — lxtaz-dash

## [Unreleased]
- Favorites fall back to the system default `/etc/xdg/lxtaz/favorites`
  (shipped by lxtaz-dock) when the user file is missing.
- Favorites shared with lxtaz-dock (`~/.config/lxtaz/favorites`, live
  reload): `Favorites` sidebar entry, right-click add/remove on tiles,
  tiles are drag sources for the dock. fr: Favoris/Ajouter/Retirer.
- Super hotkey observed with XRecord instead of XGrabKey (see README).
- Icon simplified to the application grid (four orange tiles), the magnifier
  was unreadable at panel sizes; PNG 22/24/32/48 fallbacks added (receipt,
  Makefile).
