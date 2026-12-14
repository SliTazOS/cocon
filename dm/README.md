# cocon-dm

Cocon login manager: a simple, modern replacement for slim. No theme
and no image: the greeter takes its colors from the GTK theme
(SliTaz-Dark by default), with a big clock, the date, a card with the
user's avatar (or initial), user and password, and a bottom bar with the host
name, the session list and restart / shut down.

Status: **in test**: runs on real hardware (X11 sessions, and a Wayland
session with tisse through seatd).

## How it works

One binary, two roles:

- **Daemon** (root, `/etc/init.d/cocon-dm`, `-d` to go to background):
  starts the X server with a fresh cookie, runs the greeter on it,
  checks the password against `/etc/shadow` with `crypt()` (SliTaz has
  no PAM), then starts the session as the user. When the session ends,
  it starts over.
- **Greeter** (`--greeter`, GTK3): only sends user, session and password
  to the daemon over a socket pair and waits for `ok` / `fail`. It holds
  no secret and can later run as an unprivileged user.

Sessions come from `/usr/share/xsessions/*.desktop` and
`/usr/share/wayland-sessions/*.desktop` (`Name`, `Exec`, `TryExec`,
`Hidden`, `NoDisplay`):

- **X11**: the X server keeps running; the session gets `DISPLAY`, its
  own `~/.Xauthority` and is started with `~/.xinitrc <Exec>` when the
  file exists (same as slim's `login_cmd`), else `sh -l -c "exec <Exec>"`.
- **Wayland**: the X server is stopped, the compositor gets the VT as
  controlling terminal, `seatd -u <user>` is started when no seatd runs,
  and the session runs under `dbus-run-session` when available.

Both get `XDG_RUNTIME_DIR=/run/user/<uid>`, `XDG_SESSION_TYPE`,
`XDG_SESSION_DESKTOP`, `XDG_SEAT=seat0`, `XDG_VTNR`. Session output goes
to `~/.cache/cocon-dm-session.log`, daemon messages to
`/var/log/cocon-dm.log`.

Autologin happens once per boot (`/var/run/cocon-dm.autologged`, /var/run
is cleaned at boot), so a logout brings the greeter. The last user and
session are kept in `/var/lib/cocon-dm/state`.

## Config

`/etc/cocon/dm.conf`, `[dm]` group: `xserver`, `xserver-args`, `display`,
`vt` (0: no `vtN` argument, for Xvfb tests), `autologin-user`,
`autologin-session`, `default-session` (an id like `x11/openbox`,
`wayland/labwc` or a bare name, case-insensitive), `session-start` (root
command at login, `reprise --mark-good` by default), `poweroff`,
`reboot`, `xsessions`, `wayland-sessions`. An empty `autologin-session`
logs in to the last session used, like the greeter preselects it. The
shipped default is
`default-session=cocon`: "Cocon Desktop" from the `cocon` package, next
to the classic "LXDE Desktop".

Enable: `LOGIN_MANAGER="cocon-dm"` in `/etc/rcS.conf`.

## Build, test

```sh
cd dm/src && make
make -C ../po             # translations (fr), make -C ../po install
./cocon-dm --test        # greeter only, on $DISPLAY: prints "login USER SESSION"
```

Full daemon on a private Xvfb, never on `:0`: a dm.conf with
`xserver=/usr/bin/Xvfb`, `display=:58`, `vt=0`, `poweroff=/bin/true`,
`reboot=/bin/true`, then `sudo ./cocon-dm --config that.conf`.

Tested in a KVM VM from the core x86_64 ISO rootfs (Xorg on vt7 from
rcS): wrong password refused, password login to LXDE, logout back to
the greeter, then a Wayland session where a stand-in compositor got the
VT, seat0 from `seatd -u tux` and an input device through libseat, and
X came back after it.

## User avatar

The greeter shows a user face in place of the initial when one is
found (first match): `~/.face` or `~/.face.icon`, a PNG (~96x96
recommended). The image is decoded scaled down to the avatar size and
masked to a circle; missing or invalid images fall back to the initial.

The greeter runs as root for now, so the file is checked before it is
read: not a symlink, a regular file owned by the user, under 1 MB, a PNG
of at most 4096x4096 (from its header), decoded by the PNG loader only.

## Not done yet

- `greeter-setup=`: a root command run before the greeter (xrandr,
  setxkbmap), like slim's sessionstart_cmd.
- Greeter as an unprivileged user, utmp/wtmp records, keyboard layout
  switch.
