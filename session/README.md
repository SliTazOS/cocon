# cocon (session)

The **Cocon desktop session** and the `cocon` meta package: installing
`cocon` brings every Cocon tool and adds "Cocon Desktop" to the login
manager, next to the classic "LXDE Desktop".

```
session/
├── src/cocon-session.c      <- session leader (C, libX11 only)
├── cocon-setup              <- check the Cocon desktop setup, --fix repairs it
├── data/
│   ├── Cocon.desktop        <- /usr/share/xsessions entry
│   ├── session.conf         <- /etc/cocon/session.conf: window manager
│   └── cocon-panel.desktop  <- autostart: cocon-panel (OnlyShowIn=Cocon)
├── Makefile
└── README.md, CHANGELOG.md
```

## cocon-session

The session leader of Cocon, in place of lxsession (0.6 MB of RAM for
lxsession 0.4, 0.3 MB for cocon-session). One program, one `poll()`
loop:

| Step | What |
|------|------|
| Environment | `/etc/profile.d/*.sh` as a login shell would (the login manager reads only `/etc/locale.conf`), a D-Bus session bus (`dbus-launch`) when none is running, `XDG_CURRENT_DESKTOP=Cocon`, `DESKTOP_SESSION=Cocon`, `XDG_MENU_PREFIX=lxde-`, `COCON_SESSION_PID` |
| Upgrade | `cocon-setup --migrate` and `--fix-openbox` for the home, before anything starts |
| XSETTINGS | publishes the keys of `gtk-3.0/settings.ini` (system `/etc/xdg`, then the user's): theme, icons, font, cursor, Xft. inotify follows the user file: a theme change reaches the running applications at once, no reload command |
| Window manager | `wm=` of `session.conf` (`~/.config/cocon/session.conf` wins over `/etc/cocon/session.conf`), `openbox` by default, `none` when another program starts it |
| Autostart | XDG autostart once the window manager is up (3 s at most): `~/.config/autostart` then `$XDG_CONFIG_DIRS/autostart`, a user file hides the system one of the same name; `Hidden`, `OnlyShowIn`/`NotShowIn` (Cocon), `TryExec`, `X-GNOME-Autostart-enabled=false` |
| Respawn | an entry with `X-Cocon-Respawn=true` (panel, dock, dash, ctrl, files desktop, lock watch) and the window manager start again after a crash (fatal signal or exit status not 0), 3 times a minute at most. Exit 0 or SIGTERM/KILL/INT/HUP is a choice: `kill` a tool to restart it by hand still works |
| End | SIGTERM (`cocon-logout`, `cocon-session --logout`): SIGTERM to every child, 2 s for them to leave, then the session exits and X with it. A clean window manager exit (Openbox "Exit") ends the session too |

```
cocon-session            start the session (login manager, startx)
cocon-session --reload   publish settings.ini again
cocon-session --logout   end the running session
```

The children run in their own process group (`setsid`). The log goes to
the session stderr (`/dev/tty9` with the SliTaz `.xinitrc`).

### What it does not do

- No lxsession `autostart` file (`@command` lines): LXDE only now,
  `cocon-setup` notes one that is not empty. `~/.config/autostart`
  (prefs, Startup page) is the place.
- Mouse and keyboard: `cocon-prefs --apply` (autostart) sets them at
  login from the keys it shares with LXDE (`lxsession/LXDE/desktop.conf`).
- Screen lock on idle: `cocon-lock-watch` (autostart).
- No polkit agent, clipboard manager or keyring: none ran in the
  lxsession Cocon profile either (cocon-su covers root actions).
- Wayland: the labwc session has its own autostart; settings.ini is
  read there by GTK itself.

## How the two sessions differ

Both sessions run the XDG autostart entries that match their name
(`XDG_CURRENT_DESKTOP`): the split lives in the autostart files.

| Autostart | Cocon | LXDE |
|-----------|-------|------|
| `cocon-files --desktop`, dock, dash, ctrl (`OnlyShowIn=Cocon`) | yes | no |
| `cocon-panel` (entry in this package) | yes | no |
| `lxpanel -p LXDE`, `pcmanfm --desktop`, xcompmgr (`NotShowIn=Cocon`) | no | yes (xcompmgr: no) |
| `cocon-welcome` | yes | yes |

LXDE keeps lxsession and its `desktop.conf`. The appearance of Cocon
comes from `gtk-3.0/settings.ini`, which cocon-ctrl (light/dark mode,
and `desktop.conf` too for LXDE) and cocon-prefs (fonts, cursor) write. The keyboard layout and the
window manager (Openbox, `~/.config/openbox/rc.xml`) are the same in
both.

### From lxpanel to cocon-panel

The top bar was `lxpanel -p slitaz` until cocon-panel. After the upgrade
the next login starts cocon-panel. A session already running switches
at once with `cocon-panel &`: in the Cocon session it stops lxpanel
(`lxpanelctl exit`) and takes the tray when lxpanel's goes away. In the
LXDE session it leaves lxpanel alone. The `~/.config/lxpanel/slitaz`
profile is not removed.

## cocon-setup

Checks that the Cocon desktop is the one that starts, one `ok` / `fail`
line per item; `cocon-setup --fix` repairs. Run it as each user, and as
root for the system part.

| Who | Checked |
|-----|---------|
| user | `WINDOW_MANAGER="cocon-session"` in `~/.config/slitaz/applications.conf` (slim, startx) |
| user, root | old copies in `~/.config/autostart` of the cocon, lxpanel and pcmanfm entries (no `Cocon` in `OnlyShowIn`/`NotShowIn`): they override the system ones, `--fix` renames them `*.desktop.old` |
| user, root | a user copy of `cocon-panel.desktop` that still runs lxpanel: `note`, kept (the user's choice), cocon-panel replaces it when started by hand |
| root | `LOGIN_MANAGER="cocon-dm"` in `/etc/rcS.conf` (old file kept as `/etc/rcS.conf.<old>`) |
| root | `default-session=cocon` in `/etc/cocon/dm.conf` (kept on upgrades; an explicit other session is left alone) |
| root | the system and skel `applications.conf` |
| user | a non-empty lxsession `autostart` file: `note`, LXDE runs it, Cocon does not |
| user, root | Openbox keybinds of a user `~/.config/openbox/rc.xml` (cocon-ctrl copies the system file at the first theme switch): the old `lxpanelctl run` / `menu` keys, dead in Cocon, become the session-aware ones of slitaz-configs 377 (Super+E files, Alt+F2 run, Ctrl+Alt+T terminal, Ctrl+Alt+Delete logout), and Super+L (cocon-lock) is added when no W-l key exists; only those lines change, old file kept as `rc.xml.old`. `cocon-session` runs this check alone (`--fix-openbox`) at each login |

With cocon-dm, the session picked in the greeter wins over
`applications.conf`: `.xinitrc` gets it as `$1`.

## Build

`make` (libX11), `make install DESTDIR=… PREFIX=/usr`; `VERSION=` sets
`cocon-session --version`.
