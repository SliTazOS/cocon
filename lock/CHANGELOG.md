# CHANGELOG — cocon-lock

## [Unreleased]
- Caps Lock after a wrong password: "Caps Lock is on" shows on a second
  line under "Wrong password" (and during the wait after it). It used to
  be hidden as long as the error was shown, when it is the likely reason.
- Accent color of cocon-ctrl (`ctrl.conf`, `[theme] accent`), read as
  the user after root is dropped; a dark accent is drawn lighter.
- Autostart entry (cocon-lock-watch): `X-Cocon-Respawn=true`,
  cocon-session restarts it after a crash.
- Live system: under the field, "Live system: the password is tux" while
  the password is still the login, as bootopts.sh sets it (#1091).
- LXTaz is now **Cocon**: lxtaz-lock becomes cocon-lock (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Dual screen on a RandR 1.2/1.3 server (NVIDIA driver): the prompt
  goes on the primary output's CRTC instead of the middle of the whole
  X screen. RandR 1.5 monitors stay the first choice.
- New tool: lock the X session, black screen and a password field.
  Setuid root only to read the caller's hash in /etc/shadow, root
  dropped before X, locale or fonts are touched. Plain Xlib + Xft +
  XRandR, no GTK. Keyboard and pointer grabbed (1 s of retries, exit 1
  without a fake lock when it fails), every X screen covered, raised
  again over any window mapped later, OOM killer kept away.
- Prompt centered on the primary monitor, follows screen changes:
  full name and login ("SliTaz User (tux)"), field with one dot per character, Caps Lock warning, waits
  after wrong passwords (1, 2, 4... up to 30 s). Hidden after 30 s
  without input, back on a key or a mouse move.
- `lxtaz-lock COMMAND [ARG...]` runs COMMAND once the screen is locked.
- lxtaz-lock-watch: session watcher (LXTaz autostart, not setuid),
  `~/.config/lxtaz/lock.conf` `[screen] off` and `[lock] idle` in
  minutes (defaults: off 10, idle 10, the screen turns off and locks
  together); DPMS for the screen, X screen saver timer and its
  ScreenSaverNotify event for the lock, inotify reload, one per display.
- Refuses to lock an account with a locked password (`!` or `*`): it
  could never unlock.
