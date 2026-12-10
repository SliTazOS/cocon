# cocon-welcome

First-login **welcome window** for the SliTaz desktop: a few big buttons
pointing new users at the right tools, and where to find help on the web.
Replaces the old `slitaz-doc` HTML quick start (no browser in base/core).

| Button | Runs | Shown when |
|--------|------|------------|
| Install software | `tazbox su spk-gui` | `spk-gui` installed |
| Settings | `tazbox su trame-gui` | `trame-gui` installed |
| Install SliTaz | `tazbox su tazinst-gtk` | live system only (`/` is rootfs/tmpfs) |

Help and community: pocket guide, documentation, forum, then Report a
problem (`filature-report-gtk`, when installed). Web buttons are
clickable only when a browser handles `https`; without one they are
insensitive and show their address, to be typed elsewhere. Both sections
are 2-column grids. Terminal and files are on the dock, not here, and
release notes are reached from the documentation: the window must fit a
small screen.

Pocket guide opens `/usr/share/doc/slitaz/pocket-guide.html`
(`slitaz-pocket-guide` package) with the `browser` wrapper: it picks
`pocket-guide.<lang>.html` for the session language and shows the page
as text when no browser is installed, so this button is always
clickable. Without the package it is https://doc.slitaz.org/pocket/.

Documentation opens the local handbook when the `slitaz-handbook`
package is installed: `/usr/share/doc/slitaz-handbook/handbook/index.html`, or
`<lang>/index.html` there for the session language (`fr`, `pt`...). It
opens in the browser that handles `https`. Without the package it is
https://doc.slitaz.org/.

## Usage

```
cocon-welcome              show the window (menu entry)
cocon-welcome --autostart  XDG autostart: does nothing once "Show at
                           startup" is unticked (~/.config/cocon/welcome-hide)
```

Debug: `COCON_WELCOME_DEBUG=1` prints release, live, browser, the local
handbook found and skipped buttons on stderr.

## Build

```
make -C src && make -C po
make -C src install DESTDIR=... PREFIX=/usr
make -C po install DESTDIR=... PREFIX=/usr
```

Installs the binary, the menu entry, `/etc/xdg/autostart/cocon-welcome.desktop`
and the icons. Runtime deps: gtk+3 only.
