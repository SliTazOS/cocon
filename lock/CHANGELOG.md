# CHANGELOG — lxtaz-lock

## [Unreleased]
- New tool: lock the X session, black screen and a password field.
  Setuid root only to read the caller's hash in /etc/shadow, root
  dropped before X, locale or fonts are touched. Plain Xlib + Xft +
  XRandR, no GTK. Keyboard and pointer grabbed (1 s of retries, exit 1
  without a fake lock when it fails), every X screen covered, raised
  again over any window mapped later, OOM killer kept away.
- Prompt centered on the primary monitor, follows screen changes:
  name, field with one dot per character, Caps Lock warning, waits
  after wrong passwords (1, 2, 4... up to 30 s). Hidden after 30 s
  without input, back on a key or a mouse move.
- `lxtaz-lock COMMAND [ARG...]` runs COMMAND once the screen is locked.
- Refuses to lock an account with a locked password (`!` or `*`): it
  could never unlock.
