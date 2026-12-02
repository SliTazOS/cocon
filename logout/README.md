# cocon-logout

Central **logout / reboot / shutdown** tool for SliTaz LXDE/Openbox.
Small GTK3 dialog + direct action verbs. Third tool of the
[cocon](../README.md) monorepo ("Modern tools from SliTaz for LXDE").

Replaces two legacy tools (kept untouched until this one is validated):

- `tazbox logout` (yad/GTK2, `slitaz-tools-boxes` pulls `yad-gtk2`) —
  same 3 actions, same 5 s auto-confirm, same backends.
- `lxde-logout` / `lxsession-logout` (`lxsession046`, unmaintained since
  2012) — its Shutdown/Reboot buttons only show when ConsoleKit or HAL
  answers over D-Bus; SliTaz has neither, so only Logout ever shows.
  That is the "bug": a dead backend, not a code typo.

```
logout/                  <- this tool (package + binary: cocon-logout)
├── src/
│   ├── cocon-logout.c   <- the whole program (C, ~300 lines, gtk+3 only)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo)
│   ├── LINGUAS, POTFILES.in, Makefile
│   └── fr.po            <- French translation
├── data/
│   └── cocon-logout.desktop  <- single menu entry (System)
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
./src/cocon-logout                  # action dialog (menu entry)
./src/cocon-logout lock             # lock the screen now (cocon-lock), no confirm
./src/cocon-logout suspend          # suspend, locked first, no confirm
./src/cocon-logout exit             # direct action + 5 s confirm
./src/cocon-logout reboot --force   # direct action, no confirm (cocon-ctrl)
./src/cocon-logout halt --force
./src/cocon-logout exit --dry-run   # full dialogs, action NOT executed (tests)
./src/cocon-logout --help
```

Aliases: `logout` = `exit`, `shutdown`/`poweroff` = `halt`.
Response ids 4/3/2 match the old yad `--button` exit codes, so any
script switching on `$?` keeps working.

Backends (identical to `tazbox logout`):

| Action | Command |
|--------|---------|
| exit | Cocon: `kill $COCON_SESSION_PID` (checked to be cocon-session), which ends its children and the window manager; LXDE: `kill $_LXSESSION_PID` + `openbox --exit`; openbox: `openbox --exit`; compiz: `killall compiz`; else `jwm -exit`, fallback `openbox --exit` |
| lock | `exec cocon-lock` (button hidden when cocon-lock is not installed) |
| suspend | `cocon-lock doas -n /usr/libexec/cocon-ctrl-helper suspend` (without `cocon-lock` when `[lock] suspend=false` in lock.conf); button shown only when `doas -n … can-suspend` passes |
| reboot | `reboot \|\| reboot -f` |
| halt | `poweroff \|\| poweroff -f` |

Debug: `COCON_LOGOUT_DEBUG=1` logs the chosen backend to stderr.
`LC_ALL=C` forces the English source strings.

## Testing rule (live shared desktop)

Never run a real action path (`exit`/`reboot`/`halt` without
`--dry-run`) from a shell that inherits the live session environment:
`COCON_SESSION_PID` (`_LXSESSION_PID` in LXDE) would end the real
session even with `DISPLAY` pointed elsewhere (Sep 2026 incident). Tests
always use `--dry-run` plus a sanitized env (`env -u COCON_SESSION_PID
-u _LXSESSION_PID -u XDG_CURRENT_DESKTOP`).

## Migration plan (after validation)

1. `slitaz-logout.desktop` (`slitaz-tools`): `Exec=tazbox logout` →
   `Exec=cocon-logout` — or ship `data/cocon-logout.desktop` and drop
   the old file.
2. `cocon-ctrl`: `tazbox logout %s` → `cocon-logout %s --force`
   (one line in `on_session_clicked`, frees the yad dependency chain
   and the 2 bottom panel buttons for admin/preferences tools).
3. `lxde` meta-package: stop installing `lxde-logout` +
   `lxde-logout.desktop` (dead ConsoleKit/HAL dialog).
4. `tazbox`: keep `logout)` as a deprecated shim calling `cocon-logout`
   when present (one release), then remove.
5. `waterline` (`sed s/lxsession-logout/tazbox logout/`): point at
   `cocon-logout`.

## License

BSD (see ../LICENSE).
