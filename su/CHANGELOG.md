# CHANGELOG — lxtaz-su

## [Unreleased]
- New tool: GTK3 password dialog over doas (admins in group wheel, own
  password, nopass rules) with busybox su (root password) as fallback.
  Nothing stored, not setuid.
- One quoted argument ("tazbox locale") is split into words, as tazbox su
  does: dash, dock and ctrl pass `tazbox su "a b"` entries as one word,
  doas found no such command and the app never opened.
