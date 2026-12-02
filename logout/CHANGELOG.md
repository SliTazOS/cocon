# CHANGELOG — cocon-logout

## [Unreleased]
- exit in Cocon: SIGTERM to `$COCON_SESSION_PID` (cocon-session ends its
  children and the window manager), checked to be cocon-session first.
- LXTaz is now **Cocon**: lxtaz-logout becomes cocon-logout (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Suspend: second button of the dialog and `lxtaz-logout suspend`, no
  confirmation. Locked first with lxtaz-lock (`lxtaz-lock COMMAND`,
  so the lock waits on resume) unless `[lock] suspend=false` in
  `~/.config/lxtaz/lock.conf` (lxtaz-prefs). Runs
  `doas -n /usr/libexec/lxtaz-ctrl-helper suspend`; the button only
  shows when `can-suspend` passes that way (admins of group wheel, a
  kernel with `mem` sleep): no password prompt under a locked screen.
- Lock screen: first button of the dialog and `lxtaz-logout lock`, runs
  lxtaz-lock with no confirmation (nothing is lost). The button only
  shows when lxtaz-lock is installed.
- The big dialog image is the lxtaz-icons tile of the action (log out,
  restart, shut down); the buttons keep the theme icons.
- Exit also ends an LXTaz session (`XDG_CURRENT_DESKTOP=LXTaz`), like
  LXDE: kill `$_LXSESSION_PID` and `openbox --exit`.
- Own icon in the lxtaz line (power symbol, SliTaz orange on the dark
  tile shared with dash/ctrl/dock) instead of the system one.

## 1.0 (2026-09-22, unreleased)

- New tool: central GTK3 logout/reboot/shutdown dialog + direct verbs
  (`exit|reboot|halt [--force]`), 5 s auto-confirm like `tazbox logout`.
- Backends identical to `tazbox logout` (openbox/jwm/lxsession, reboot,
  poweroff). Response ids 4/3/2 kept for script compat.
- Menu entry `lxtaz-logout.desktop`, French translation.
- Undecorated dialogs on a fullscreen dark overlay (freezes the desktop,
  Escape cancels); tall button column instead of a small yad box.
- Not yet wired: tazbox/lxde-logout/lxtaz-ctrl still point at the old
  tools until this one is validated on the live desktop.
