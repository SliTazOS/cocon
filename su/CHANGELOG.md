# CHANGELOG — lxtaz-su

## [Unreleased]
- New tool: GTK3 password dialog over doas (admins in group wheel, own
  password, nopass rules) with busybox su (root password) as fallback.
  Nothing stored, not setuid.
- One quoted argument ("tazbox locale") is split into words, as tazbox su
  does: dash, dock and ctrl pass `tazbox su "a b"` entries as one word,
  doas found no such command and the app never opened.
- XDG_CONFIG_HOME, XDG_DATA_HOME, XDG_CACHE_HOME and XDG_RUNTIME_DIR
  unset for the command: busybox su kept them and root wrote its files
  in the user's home, owned by root.
