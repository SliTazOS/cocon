# lxtaz-su

Run a desktop command as root: a small GTK3 password dialog in front of
**doas** (opendoas), with busybox **su** as a fallback. It replaces the
yad dialog of `tazbox su` for LXTaz.

```sh
lxtaz-su spk-gui
lxtaz-su /usr/libexec/lxtaz-ctrl-helper wifi off wlan0
```

## How it works

One quoted argument (`lxtaz-su "tazbox locale"`) is split into words,
as tazbox su does.

1. Already root: run the command.
2. doas installed: `doas -- COMMAND` in a pty. With the SliTaz
   `/etc/doas.conf` (package opendoas), members of group `wheel` are the
   admins: they give **their own** password, none at all for `nopass`
   rules (the lxtaz-ctrl helper). The password is asked at every launch
   (see the known limit below).
3. doas refuses (not in wheel, no doas.conf) or is missing: `su -c` in a
   pty, the **root** password, like tazbox su.

The prompt is a fullscreen dark overlay like lxtaz-logout: it covers the
desktop and grabs the keyboard while it is up, says which password it
wants (your account with doas, root with su), Escape cancels, Enter
validates. It only shows up when the backend prints its password prompt:
a `nopass` rule runs the command with no window at all. Three tries, then
exit 1; Cancel exits 1; otherwise the exit code is the command's.

## Security

- Nothing is stored. The password goes from the entry to the backend's
  pty and the copy is wiped; GtkEntryBuffer zeroes its own text.
  (tazbox su can save the root password in clear text in
  `~/.config/slitaz/subox.conf`: lxtaz-su never does.)
- lxtaz-su is not setuid and parses nothing as root: doas or su check the
  password and run the command, so its bugs cannot give root.
- Fine-grained, password-free actions are doas `cmd` rules on small
  helpers taking checked plain words, never on a shell or a GUI app.

Known limit: doas `persist` is keyed on the parent process, session and
tty, all new at each lxtaz-su launch (one pty per run), so it never
carries over between two desktop launches (it does in a terminal). By
choice: no daemon to keep a session alive, each root launch is confirmed.

## Build, test

```sh
cd su/src && make
LXTAZ_SU_DEBUG=1 ./lxtaz-su id     # backend, prompt and output on stderr
```
