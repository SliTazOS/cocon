# CHANGELOG — cocon (session)

## [Unreleased]
- New: **cocon-session** in C (libX11 only) replaces lxsession in the
  Cocon session: profile.d and D-Bus environment, XSETTINGS from
  `gtk-3.0/settings.ini` followed with inotify (live theme change, no
  reload command), window manager from `/etc/cocon/session.conf`
  (`wm=openbox`), XDG autostart once the window manager is up, respawn
  of the `X-Cocon-Respawn=true` entries after a crash, SIGTERM ends the
  session (`--logout`), `--reload`. 0.3 MB of RAM instead of 0.6 MB; the
  `cocon` package no longer needs lxsession046. `cocon-setup` drops the
  `/etc/xdg/lxsession/Cocon` check and notes a non-empty lxsession
  `autostart` file (LXDE only now).
- LXTaz is now **Cocon**: `cocon-session`, `cocon-setup`, `Cocon.desktop`,
  `XDG_CURRENT_DESKTOP=Cocon`. `cocon-setup --migrate` (run at login by
  `cocon-session`, and as root by the package) renames what an LXTaz
  system left: `~/.config/lxtaz`, caches, autostart copies, the names in
  mimeapps.list, openbox `rc.xml`, applications.conf, lxpanel and pcmanfm
  configs; as root `/etc/lxtaz/dm.conf`, `/etc/xdg/lxtaz`, the dm state
  and `LOGIN_MANAGER` in `/etc/rcS.conf`.
- lxtaz-setup adds Super+L (lxtaz-lock) to a user Openbox `rc.xml`
  that has no W-l key, like the other keybinds of slitaz-configs.
- `lxtaz-session` loads `/etc/profile.d/*.sh` before the session starts,
  as a login shell would (lxtaz-dm reads only `/etc/locale.conf`): kime's
  `XMODIFIERS` now reaches the programs started from the menu, so
  LibreOffice (X11 VCL) and other XIM programs type Hangul.
- Openbox keybinds of an old user `rc.xml` copy (made by the lxtaz-ctrl
  theme switch) follow slitaz-configs 377: `lxtaz-setup` checks them,
  `--fix-openbox` repairs only them and `lxtaz-session` runs it at each
  login. Super+E files, Alt+F2 run, Ctrl+Alt+T terminal, Ctrl+Alt+Delete
  logout instead of the `lxpanelctl` keys, dead in the LXTaz session.
- The LXTaz top bar is now lxtaz-panel (autostart `lxtaz-panel.desktop`,
  was `lxpanel -p slitaz`). `lxtaz-setup` notes a user copy of that
  entry that still runs lxpanel and keeps it.
- New: `lxtaz-setup` checks the LXTaz desktop setup (user window
  manager, stale autostart copies; as root rcS.conf login manager,
  lxtaz-dm default session) and `--fix` repairs it.
- New: "LXTaz Desktop" session (`lxtaz-session`, lxsession profile
  LXTaz) and the `lxtaz` meta package. The LXTaz tools start only there
  (`OnlyShowIn=LXTaz`), "LXDE Desktop" is the classic LXDE again.
