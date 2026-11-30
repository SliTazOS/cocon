# cocon-lock

Lock the X session: a black screen and a password field, nothing else.
The session stays open with its windows; type your password and find
everything as it was. Logout closes every window, a lock does not.

```sh
cocon-lock                        # lock until the password is typed
cocon-lock trame power suspend    # lock, then suspend
```

Exit status: 0 when unlocked, 1 when the screen could not be locked
(another lock or a menu holds the keyboard, no display, unusable
password). A caller that suspends must check it was locked: with a
COMMAND, the command only runs once the lock is in place.

## Keys

Enter checks the password, Backspace deletes a character, Escape or
Ctrl+U clears the field. After a wrong password, keys are ignored for
1 s, then 2, 4, 8... up to 30 s. The prompt goes away after 30 s
without input; any key or mouse move brings it back (the key counts).

## How it works

- **Setuid root, for one thing**: SliTaz has no PAM and `/etc/shadow`
  is `root:root 0640`. As root, cocon-lock reads the hash of the user
  who started it (`getuid()`, never a name from the command line),
  sets `oom_score_adj` to -1000 so the OOM killer cannot unlock the
  screen, then drops root for good (`setgroups`, `setgid`, `setuid`,
  and checks root cannot come back). Locale, X, fonts and input method
  all come after.
- **Plain Xlib + Xft + XRandR**, no GTK: GTK refuses to run setuid, and
  a GTK window with a setuid helper is two processes, two ways to crash
  into an unlocked screen. All three libraries are on the core ISOs.
- **Lock**: one override-redirect black window per X screen, invisible
  cursor, keyboard and pointer grabbed. A window mapped over it later
  (notification, menu) makes it raise itself again.
- **Input**: local input method only (`@im=none`): dead keys and
  compose work, no IM daemon sees the password. The buffer is wiped
  after each try and on Escape.
- An account with a locked password (`!` or `*` in shadow) is never
  locked: it could not be unlocked. An empty password unlocks with
  Enter, like login(1).

## Known limits, by design

Like every X screen locker (slock, i3lock, xscreensaver):

- **VT switching stays open**: Ctrl+Alt+F1 reaches a text console,
  which asks for its own login. The X session behind is not reachable
  from there.
- **A process of the same user can kill the lock** (`kill`, or from
  an SSH login as that user) and unlock the screen. Only someone who is
  already that user can do it.
- **Ctrl+Alt+Backspace** kills the X server, and with it the session,
  if it is enabled in the X config.
- **X11 only**: under Wayland (tisse) locking is the compositor's job.

## Test build

`make test` builds `cocon-lock-test`: password `test`, no shadow, no
setuid, never installed. Run it on your own Xvfb (`Xvfb :N`), never on
the user's `:0`.

## Build

Dependencies: `xorg-libX11`, `xorg-libXft`, `xorg-libXrandr`,
`xorg-libXext`, `xorg-libXss` (all on the core ISOs); build: the `-dev`
packages and `gettext-tools`.

```sh
make -C src && make -C po
make -C src install DESTDIR=... PREFIX=/usr   # installs 4755 root
make -C po install DESTDIR=... PREFIX=/usr
```

The package must keep the binary `root:root 4755` (`install -m4755`
runs as root in cook).

## Triggers

- **Super+L**: Openbox keybind of slitaz-configs; `cocon-setup` adds it
  to a user `rc.xml` copy that has none.
- **cocon-logout**: "Lock screen" button (shown only when cocon-lock is
  installed) and `cocon-logout lock`.

## Idle: cocon-lock-watch

A small session watcher, started in the Cocon session by
`/etc/xdg/autostart/cocon-lock-watch.desktop`. Not setuid: it only runs
cocon-lock. It reads `~/.config/cocon/lock.conf`, else
`/etc/xdg/cocon/lock.conf` (a flavor's defaults, never packaged), else
its built-in defaults:

```ini
[screen]
off=10     # minutes before the screen turns off (DPMS), 0 = never

[lock]
idle=10    # minutes without input before the session locks, 0 = never
```

- The screen off delay goes to DPMS (standby = suspend = off), the lock
  delay to the X screen saver timer (the defaults turn the screen off and
  lock together), whose own `ScreenSaverNotify`
  event starts cocon-lock: no polling, no xautolock. Without an idle
  lock the timer is off, so X never blanks the screen by itself.
- The file is followed with inotify: a change from cocon-prefs or a
  text editor applies at once.
- One watcher per display (`_COCON_LOCK_WATCH` X selection); a second
  one exits quietly.
- Videos: cocon-player resets the X screen saver every 30 s while a
  video plays, so the screen neither turns off nor locks. Other players
  must do the same (mpv does, a browser may not).
- `COCON_LOCK_DEBUG=1 cocon-lock-watch` prints what it applies and sees.

## Settings and suspend

- **cocon-prefs**, "Screen and lock" page: the two delays, "Lock
  before suspend" (`[lock] suspend`, default true), Lock now.
- **cocon-logout**, Suspend: `cocon-lock doas -n
  /usr/libexec/cocon-ctrl-helper suspend`, the lock is in place before
  the machine sleeps and waits on resume.
