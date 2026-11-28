# CHANGELOG — lxtaz-remote

## 1.0 (2026-11-28, unreleased)

- New tool: saved SSH servers on the left, host, user, port, key and
  extra options on the right, Open Terminal (ssh), Send Files, Send
  Folder and Download (scp) in a terminal window.
- Works with dropbear and openssh; the password is asked by ssh/scp in
  the terminal, never stored.
- Imports the hosts remembered by scp-box on first run.
- Own icon in the lxtaz line (terminal screen with signal arcs inside), saved servers
  shown with the new `lxtaz-server` tile of lxtaz-icons, menu entry,
  French translation, empty tr/ko for the translators.
- Replaces `tazbox ssh` and scp-box, removed from slitaz-tools.
