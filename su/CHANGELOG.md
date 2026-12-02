# CHANGELOG — cocon-su

## [Unreleased]
- Live system (`/` in rootfs or tmpfs): the dialog adds "Live system: the
  password is tux" (the user's name, set by bootopts.sh), or root for the
  root password: a live user thought no account was set up yet (#1091).
- LXTaz is now **Cocon**: lxtaz-su becomes cocon-su (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Dialog image and window icon: the lxtaz-password tile of lxtaz-icons.
- New tool: GTK3 password dialog over doas (admins in group wheel, own
  password, nopass rules) with busybox su (root password) as fallback.
  Nothing stored, not setuid.
- One quoted argument ("tazbox locale") is split into words, as tazbox su
  does: dash, dock and ctrl pass `tazbox su "a b"` entries as one word,
  doas found no such command and the app never opened.
- XDG_CONFIG_HOME, XDG_DATA_HOME and XDG_CACHE_HOME unset for the
  command: busybox su kept them and root wrote its files in the user's
  home, owned by root.
- Root GUI apps open under Wayland (tisse): the command gets an absolute
  WAYLAND_DISPLAY and its own XDG_RUNTIME_DIR, /run/user/0, made on the
  first Wayland run after boot (GTK refuses Wayland without a runtime
  dir and crashes when libwayland cannot make its shm files there).
  doas needs WAYLAND_DISPLAY in its setenv list (opendoas doas.conf).
