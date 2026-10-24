# CHANGELOG — lxtaz (session)

## [Unreleased]
- New: `lxtaz-setup` checks the LXTaz desktop setup (user window
  manager, lxsession profile, stale autostart copies; as root rcS.conf
  login manager, lxtaz-dm default session) and `--fix` repairs it.
- New: "LXTaz Desktop" session (`lxtaz-session`, lxsession profile
  LXTaz) and the `lxtaz` meta package. The LXTaz tools start only there
  (`OnlyShowIn=LXTaz`), "LXDE Desktop" is the classic LXDE again.
