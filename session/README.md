# lxtaz (session)

The **LXTaz desktop session** and the `lxtaz` meta package: installing
`lxtaz` brings every LXTaz tool and adds "LXTaz Desktop" to the login
manager, next to the classic "LXDE Desktop".

```
session/
├── lxtaz-session            <- session script: lxsession -s LXTaz -e LXTaz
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

## Build

No compiled code: `make install DESTDIR=… PREFIX=/usr`.
