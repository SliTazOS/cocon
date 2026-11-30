# cocon-icons

One set of tiles shared by the SliTaz desktop tools (cocon-ctrl,
cocon-welcome, cocon-logout, trame-gui...), so a Wi-Fi, a disk or a
battery looks the same in every tool, whatever the icon theme.

## How they live next to the icon theme

The SVGs go to `/usr/share/icons/hicolor/scalable/apps/`. hicolor is the
fallback of every icon theme, and no theme has a `cocon-*` name, so the
lookup always ends on our tile. Nothing is overridden: standard names
(`network-wireless`, `battery`...) stay the theme's, for every other
application.

A tool asks for `cocon-wifi` and may keep a theme name as fallback, for
a desktop without this package. With a list of names, GTK tries each
theme of the chain for every name in turn, so a theme name would win over
hicolor: look the names up one by one (`gtk_icon_theme_lookup_icon`) and
take the first found.

## Style

- 64x64 viewBox, dark tile `#22252b`, `rx` 14, border `#3a3e46`.
- White flat glyph, one SliTaz orange `#f09609` accent.
- Off states dimmed: `#4a4f58` and `#8a8f98`. Caution: red `#e5484d`.
- Flat shapes only, readable at 22-24 px.

Objects get a tile, with a variant per state (`cocon-wifi-signal-weak`,
`cocon-sound-muted`). Signs of the interface (check, warning, lock,
refresh, back, the session buttons) stay the theme's `-symbolic` icons,
so they follow the theme colour.

The set grows when a tool needs a tile, it does not try to be a theme.

## Tiles

| Thing | Names |
|-------|-------|
| Wi-Fi | `cocon-wifi`, `-wifi-signal-ok`, `-wifi-signal-weak`, `-wifi-signal-none` |
| Wired network | `cocon-wired`, `-wired-off` |
| Server | `cocon-server` (cocon-remote) |
| Bluetooth | `cocon-bluetooth`, `-bluetooth-off` |
| Sound | `cocon-sound`, `-sound-low`, `-sound-muted` |
| Battery | `cocon-battery`, `-battery-low`, `-battery-caution`, `-plug` |
| Screen | `cocon-display`, `-laptop`, `-brightness`, `-dark`, `-light` |
| Hardware | `cocon-hardware`, `-memory`, `-graphics`, `-camera` |
| Storage | `cocon-storage`, `-disk`, `-disc`, `-folder`, `-home` |
| Accounts | `cocon-users`, `-user` |
| Printers | `cocon-printer` |
| Settings | `cocon-lang`, `-time` |
| Session | `cocon-logout`, `-reboot`, `-shutdown`, `-password`, `-lock` (a screen with a padlock: cocon-lock, the cocon-ctrl lock button) |
| Welcome | `cocon-install`, `-terminal`, `-forum`, `-help`, `-news` |
| Packages | `cocon-update` |
| Notifications | `cocon-notification` (cocon-panel, for notifications without an icon) |
| Application categories | `cocon-cat-internet`, `-cat-multimedia`, `-cat-graphics`, `-cat-office`, `-cat-games`, `-cat-development`, `-cat-accessories`, `-cat-system` |

## Install

```
make install DESTDIR=... PREFIX=/usr
gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor
```
