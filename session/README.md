# lxtaz (session)

The **LXTaz desktop session** and the `lxtaz` meta package: installing
`lxtaz` brings every LXTaz tool and adds "LXTaz Desktop" to the login
manager, next to the classic "LXDE Desktop".

```
session/
├── lxtaz-session            <- session script: lxsession -s LXTaz -e LXTaz
├── lxtaz-setup              <- check the LXTaz desktop setup, --fix repairs it
├── data/
│   ├── LXTaz.desktop        <- /usr/share/xsessions entry
│   └── lxtaz-panel.desktop  <- autostart: lxtaz-panel (OnlyShowIn=LXTaz)
├── Makefile
└── README.md, CHANGELOG.md
```

## How the two sessions differ

lxsession exports `XDG_CURRENT_DESKTOP` from its `-e` option and runs the
XDG autostart entries that match it. No session program of our own: the
split lives in the autostart files.

| Autostart | LXTaz | LXDE |
|-----------|-------|------|
| `lxtaz-files --desktop`, dock, dash, ctrl (`OnlyShowIn=LXTaz`) | yes | no |
| `lxtaz-panel` (entry in this package) | yes | no |
| `lxpanel -p LXDE`, `pcmanfm --desktop`, xcompmgr (`NotShowIn=LXTaz`) | no | yes (xcompmgr: no) |
| `lxtaz-welcome` | yes | yes |

Both sessions share one lxsession config: `/etc/xdg/lxsession/LXTaz` is
a link to `LXDE`, and `lxtaz-session` links `~/.config/lxsession/LXTaz`
to the user's `LXDE` profile. Theme, keyboard and window manager
(Openbox, `~/.config/openbox/rc.xml`) are the same in both.

### From lxpanel to lxtaz-panel

The top bar was `lxpanel -p slitaz` until lxtaz-panel. After the upgrade
the next login starts lxtaz-panel. A session already running switches
at once with `lxtaz-panel &`: in the LXTaz session it stops lxpanel
(`lxpanelctl exit`) and takes the tray when lxpanel's goes away. In the
LXDE session it leaves lxpanel alone. The `~/.config/lxpanel/slitaz`
profile is not removed.

## lxtaz-setup

Checks that the LXTaz desktop is the one that starts, one `ok` / `fail`
line per item; `lxtaz-setup --fix` repairs. Run it as each user, and as
root for the system part.

| Who | Checked |
|-----|---------|
| user | `WINDOW_MANAGER="lxtaz-session"` in `~/.config/slitaz/applications.conf` (slim, startx) |
| user, root | old copies in `~/.config/autostart` of the lxtaz, lxpanel and pcmanfm entries (no `LXTaz` in `OnlyShowIn`/`NotShowIn`): they override the system ones, `--fix` renames them `*.desktop.old` |
| user, root | a user copy of `lxtaz-panel.desktop` that still runs lxpanel: `note`, kept (the user's choice), lxtaz-panel replaces it when started by hand |
| root | `LOGIN_MANAGER="lxtaz-dm"` in `/etc/rcS.conf` (old file kept as `/etc/rcS.conf.<old>`) |
| root | `default-session=lxtaz` in `/etc/lxtaz/dm.conf` (kept on upgrades; an explicit other session is left alone) |
| root | `/etc/xdg/lxsession/LXTaz`, the system and skel `applications.conf` |
| user, root | Openbox keybinds of a user `~/.config/openbox/rc.xml` (lxtaz-ctrl copies the system file at the first theme switch): the old `lxpanelctl run` / `menu` keys, dead in LXTaz, become the session-aware ones of slitaz-configs 377 (Super+E files, Alt+F2 run, Ctrl+Alt+T terminal, Ctrl+Alt+Delete logout), and Super+L (lxtaz-lock) is added when no W-l key exists; only those lines change, old file kept as `rc.xml.old`. `lxtaz-session` runs this check alone (`--fix-openbox`) at each login |

With lxtaz-dm, the session picked in the greeter wins over
`applications.conf`: `.xinitrc` gets it as `$1`.

## Build

No compiled code: `make install DESTDIR=… PREFIX=/usr`.
