# CHANGELOG — cocon-welcome

## [Unreleased]
- Fewer, shorter tiles for small screens: Terminal, Manage files and
  Release notes are gone (terminal and files are on the dock, release
  notes go with the documentation); Report a problem moves to "Help and
  community". The pocket guide no longer shows its local path, and web
  buttons show their address only when insensitive (no browser).
  1366x768 shows everything without scrolling.
- LXTaz is now **Cocon**: lxtaz-welcome becomes cocon-welcome (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Pocket guide button, first in "Help and community" (cocon-guide icon):
  opens /usr/share/doc/slitaz/pocket-guide.html (slitaz-pocket-guide
  package) through the `browser` wrapper, which picks
  `pocket-guide.<lang>.html` and shows the page as text without a browser;
  https://doc.slitaz.org/pocket/ when the package is not installed.
  Documentation now comes before Forum.
- Documentation opens the local handbook in the browser when the
  slitaz-handbook package is installed (/usr/share/doc/slitaz-handbook/handbook,
  `<lang>/index.html` for the session language when present), and
  doc.slitaz.org otherwise, as before.
- Small screens: the sections scroll and Close stays visible (800x600 hid
  it). No change from 1024x768 up.
- Entry icons are the lxtaz-icons tiles (install, terminal, forum,
  documentation, release notes) and the spk and trame-gui icons.
- Root entries run through lxtaz-su when installed (doas, the user's own
  password), like the dock and the dash; Install SliTaz uses `tazbox su`
  instead of the old subox dialog.
- Terminal entry runs the `terminal` wrapper (TazTerm by default), not
  sakura; its text says su, sudo is not on the ISOs.
- Wider window, "Get started" and "Help and community" as 2-column
  grids with more spacing; forum, documentation and release notes are
  buttons like the tools (address shown, insensitive without a browser).
- Bug report button uses the filature-report icon.
- Forum button uses the applications-internet icon: internet-group-chat
  is only in Tango, not on the ISOs (missing icon shown).

## 1.0 (2026-10-13, unreleased)

- New tool: GTK3 welcome window for SliTaz 5.1, replaces the slitaz-doc
  HTML quick start and desktop file.
- Buttons for spk-gui, trame-gui, tazinst-gtk (live only), sakura and
  filature-report-gtk, each shown only when installed.
- Help links: maille.slitaz.org, doc.slitaz.org, release notes on
  www.slitaz.org; plain text when no browser is installed.
- XDG autostart with a "Show at startup" checkbox, menu entry, own icon,
  French translation.
