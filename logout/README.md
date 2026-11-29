# lxtaz-logout

Central **logout / reboot / shutdown** tool for SliTaz LXDE/Openbox.
Small GTK3 dialog + direct action verbs. Third tool of the
[lxtaz](../README.md) monorepo ("Modern tools from SliTaz for LXDE").

Replaces two legacy tools (kept untouched until this one is validated):

- `tazbox logout` (yad/GTK2, `slitaz-tools-boxes` pulls `yad-gtk2`) —
  same 3 actions, same 5 s auto-confirm, same backends.
- `lxde-logout` / `lxsession-logout` (`lxsession046`, unmaintained since
  2012) — its Shutdown/Reboot buttons only show when ConsoleKit or HAL
  answers over D-Bus; SliTaz has neither, so only Logout ever shows.
  That is the "bug": a dead backend, not a code typo.

```
logout/                  <- this tool (package + binary: lxtaz-logout)
├── src/
│   ├── lxtaz-logout.c   <- the whole program (C, ~300 lines, gtk+3 only)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo)
│   ├── LINGUAS, POTFILES.in, Makefile
│   └── fr.po            <- French translation
├── data/
│   └── lxtaz-logout.desktop  <- single menu entry (System)
└── CHANGELOG.md         <- change log
```

## Build

```sh
# SliTaz: build dependencies
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
cd src && make
cd ../po && make   # .po -> .mo (msgfmt --check validates format strings)
```

Runtime deps: `gtk+3` — already present on SliTaz LXDE.

## Use

```sh
./src/lxtaz-logout                  # action dialog (menu entry)
./src/lxtaz-logout lock             # lock the screen now (lxtaz-lock), no confirm
./src/lxtaz-logout suspend          # suspend, locked first, no confirm
./src/lxtaz-logout exit             # direct action + 5 s confirm
./src/lxtaz-logout reboot --force   # direct action, no confirm (lxtaz-ctrl)
./src/lxtaz-logout halt --force
./src/lxtaz-logout exit --dry-run   # full dialogs, action NOT executed (tests)
./src/lxtaz-logout --help
```

Aliases: `logout` = `exit`, `shutdown`/`poweroff` = `halt`.
Response ids 4/3/2 match the old yad `--button` exit codes, so any
script switching on `$?` keeps working.

Backends (identical to `tazbox logout`):

| Action | Command |
|--------|---------|
| exit | LXDE: `kill $_LXSESSION_PID` + `openbox --exit`; openbox: `openbox --exit`; compiz: `killall compiz`; else `jwm -exit`, fallback `openbox --exit` |
| lock | `exec lxtaz-lock` (button hidden when lxtaz-lock is not installed) |
| suspend | `lxtaz-lock doas -n /usr/libexec/lxtaz-ctrl-helper suspend` (without `lxtaz-lock` when `[lock] suspend=false` in lock.conf); button shown only when `doas -n … can-suspend` passes |
| reboot | `reboot \|\| reboot -f` |
| halt | `poweroff \|\| poweroff -f` |

Debug: `LXTAZ_LOGOUT_DEBUG=1` logs the chosen backend to stderr.
`LC_ALL=C` forces the English source strings.

## Testing rule (live shared desktop)

Never run a real action path (`exit`/`reboot`/`halt` without
`--dry-run`) from a shell that inherits the live session environment:
`_LXSESSION_PID` would kill the real lxsession even with `DISPLAY`
pointed elsewhere (Sep 2026 incident). Tests always use `--dry-run`
plus a sanitized env (`env -u _LXSESSION_PID -u XDG_CURRENT_DESKTOP`).

## Migration plan (after validation)

1. `slitaz-logout.desktop` (`slitaz-tools`): `Exec=tazbox logout` →
   `Exec=lxtaz-logout` — or ship `data/lxtaz-logout.desktop` and drop
   the old file.
2. `lxtaz-ctrl`: `tazbox logout %s` → `lxtaz-logout %s --force`
   (one line in `on_session_clicked`, frees the yad dependency chain
   and the 2 bottom panel buttons for admin/preferences tools).
3. `lxde` meta-package: stop installing `lxde-logout` +
   `lxde-logout.desktop` (dead ConsoleKit/HAL dialog).
4. `tazbox`: keep `logout)` as a deprecated shim calling `lxtaz-logout`
   when present (one release), then remove.
5. `waterline` (`sed s/lxsession-logout/tazbox logout/`): point at
   `lxtaz-logout`.

## License

BSD (see ../LICENSE).
