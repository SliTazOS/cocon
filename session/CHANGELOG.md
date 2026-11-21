# CHANGELOG — lxtaz (session)

## [Unreleased]
- The LXTaz top bar is now lxtaz-panel (autostart `lxtaz-panel.desktop`,
  was `lxpanel -p slitaz`). `lxtaz-setup` notes a user copy of that
  entry that still runs lxpanel and keeps it.
- New: `lxtaz-setup` checks the LXTaz desktop setup (user window
  manager, stale autostart copies; as root rcS.conf login manager,
  lxtaz-dm default session) and `--fix` repairs it.
- New: "LXTaz Desktop" session (`lxtaz-session`, lxsession profile
  LXTaz) and the `lxtaz` meta package. The LXTaz tools start only there
  (`OnlyShowIn=LXTaz`), "LXDE Desktop" is the classic LXDE again.
