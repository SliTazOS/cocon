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
│   └── lxtaz-panel.desktop  <- autostart: lxpanel -p slitaz (OnlyShowIn=LXTaz)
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
| `lxpanel -p slitaz` (this package) | yes | no |
| `lxpanel -p LXDE`, `pcmanfm --desktop`, xcompmgr (`NotShowIn=LXTaz`) | no | yes (xcompmgr: no) |
| `lxtaz-welcome` | yes | yes |

Both sessions share one lxsession config: `/etc/xdg/lxsession/LXTaz` is
a link to `LXDE`, and `lxtaz-session` links `~/.config/lxsession/LXTaz`
to the user's `LXDE` profile. Theme, keyboard and window manager
(Openbox, `~/.config/openbox/rc.xml`) are the same in both.

## lxtaz-setup

Checks that the LXTaz desktop is the one that starts, one `ok` / `fail`
line per item; `lxtaz-setup --fix` repairs. Run it as each user, and as
root for the system part.

| Who | Checked |
|-----|---------|
| user | `WINDOW_MANAGER="lxtaz-session"` in `~/.config/slitaz/applications.conf` (slim, startx) |
| user | `~/.config/lxsession/LXTaz` link to the `LXDE` profile |
| user, root | old copies in `~/.config/autostart` of the lxtaz, lxpanel and pcmanfm entries (no `LXTaz` in `OnlyShowIn`/`NotShowIn`): they override the system ones, `--fix` renames them `*.desktop.old` |
| root | `LOGIN_MANAGER="lxtaz-dm"` in `/etc/rcS.conf` (old file kept as `/etc/rcS.conf.<old>`) |
| root | `default-session=lxtaz` in `/etc/lxtaz/dm.conf` (kept on upgrades; an explicit other session is left alone) |
| root | `/etc/xdg/lxsession/LXTaz`, the system and skel `applications.conf` |

With lxtaz-dm, the session picked in the greeter wins over
`applications.conf`: `.xinitrc` gets it as `$1`.

## Build

No compiled code: `make install DESTDIR=… PREFIX=/usr`.
