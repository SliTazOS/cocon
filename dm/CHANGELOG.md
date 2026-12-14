# cocon-dm changelog

## [Unreleased]
- User avatar: show `~/.face` / `~/.face.icon` in the greeter card,
  decoded scaled to the avatar size and masked to a circle; falls back to
  the initial (PR #2 by retux). The greeter runs as root: the file is
  opened without following a link, must be owned by the user, a PNG under
  1 MB and 4096x4096, decoded by the PNG loader only.
- Live system: the card says "Live system: user tux, password tux" when
  the first user's password is still its name, as bootopts.sh sets it;
  the daemon checks it and passes `COCON_DM_LIVE` to the greeter (#1091).
- LXTaz is now **Cocon**: lxtaz-dm becomes cocon-dm (binary, init script,
  `/etc/cocon/dm.conf`, `/var/lib/cocon-dm`). Entries below keep the old name.

- Autologin with no `autologin-session`: the last session used (as the
  greeter preselects it), `default-session` only when none is known yet.
  It took `default-session`, an old `lxde` there logged an LXTaz user
  into LXDE.
- Default session: `lxtaz` (LXTaz Desktop) instead of `lxde`.
- Prototype: root daemon (X server with cookie, shadow + crypt login,
  X11 and Wayland sessions, autologin once per boot, last user and
  session remembered) and GTK3 greeter (clock, date, user initial,
  password, session list, restart / shut down), colors from the GTK theme.
- VM test fixes: unquote LANG from /etc/locale.conf, X server output
  out of the daemon log, no DISPLAY in Wayland sessions (/etc/profile
  sets one), the VT goes back to group tty after a Wayland session.
- Polish: the preselected user name is no longer highlighted; restart
  and shut down are icon + text pills, shut down turns red on hover.
- Session list in a popover that opens up: the combo box at the screen
  bottom pushed every session after the active one off screen.
- French translation (po/fr.po); session names use the .desktop Name[fr].
- Init script runs `tazx video` before the daemon, as slim's does.
- X runs with -noreset: the greeter quitting and setxkbmap in .xinitrc
  each reset the server (black screen, X cursor) before the desktop.
- User box: entry rounded on the left only, list button on the right.
