# cocon-ctrl

GNOME-style **quick-settings dropdown** for SliTaz LXDE/Openbox. Small panel
anchored top-right: Wi-Fi, Bluetooth, dark mode, sound, live stats, session
actions — toggled with **Ctrl+Super**. Second tool of the
[cocon](../README.md) monorepo ("Modern tools from SliTaz for LXDE").

```
ctrl/                    <- this tool (package + binary: cocon-ctrl)
├── src/
│   ├── cocon-ctrl.c     <- the whole program (C, ~1200 lines, 0 exotic deps)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo)
│   ├── LINGUAS, POTFILES.in, Makefile
│   └── fr.po            <- French translation
├── CHANGELOG.md         <- change log (read before modifying)
├── data/
│   ├── cocon-ctrl.desktop
│   ├── cocon-ctrl-daemon.desktop
│   ├── lxpanel-launchbar-snippet.txt  <- far-right 1-click panel button
│   └── icons/hicolor/
│       ├── scalable/apps/cocon-ctrl.svg
│       └── 22x22,24x24,32x32,48x48/apps/cocon-ctrl.png  <- PNG fallbacks
└── stuff/
    ├── cocon-ctrl-panel-setup    <- adds the 1-click launchbar button
    └── lxpanel-batt-gray.patch   <- batt gray + red-low (needs wok cook)
```

## Build

```sh
# SliTaz: build dependencies
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
cd src && make
cd ../po && make   # .po -> .mo (msgfmt --check validates format strings)
```

Runtime deps: `gtk+3`, X11 — already present on SliTaz LXDE.

## Use

```sh
./src/cocon-ctrl            # toggle the panel (single-instance)
./src/cocon-ctrl --toggle   # same
./src/cocon-ctrl --theme dark   # or light: the dark mode switch, from scripts and cocon-prefs
./src/cocon-ctrl --accent '#3584e4'   # or default: accent color of both modes
./src/cocon-ctrl --show     # force show
./src/cocon-ctrl --hide     # hide
./src/cocon-ctrl --daemon   # background + Ctrl+Super (default via autostart)
./src/cocon-ctrl --quit     # quit the instance
./stuff/cocon-ctrl-panel-setup   # add the 1-click launchbar button (far right)
```

The panel closes on focus-out, **Escape** or **Ctrl+Super**.

## Backends (all stock SliTaz commands, run async)

| Row | Status source (2 s poll) | Action |
|-----|--------------------------|--------|
| Wi-Fi | first wireless iface in `/sys/class/net` (`phy80211`/`wireless`; row hidden if none) + `operstate` + `iwconfig` (ESSID, quality) | `cocon-su cocon-ctrl-helper wifi on/off <iface>`: `ifconfig <iface> up/down` + `/etc/init.d/network.sh start/stop` (+ `WIFI=` in `/etc/network.conf`); « Networks… » opens `trame-gui wifi` (through cocon-su) |
| Bluetooth | `/sys/class/bluetooth` or a USB chip (class `e0/01/01`, driver may be kept out at boot; row hidden if neither), `trame bluetooth status --json` (`BT_TIMEOUT=2`, 2 s poll; kernel rfkill if no trame) | `cocon-su cocon-ctrl-helper bt on/off` → `trame bluetooth power on/off` (on-demand bluetoothd, rfkill unblock); switch frozen until backend confirms (12 s max), address shown when on; « Devices… » opens `cocon-su trame-gui bluetooth` (scan/pair page, root) |
| Dark mode | `gtk-theme-name` in `settings.ini` | Full `slitaz-darkmode/apply.sh` parity in C: GTK2/GTK3, icons, lxsession, Openbox, panel colors, wallpaper through Cocon Files (files.conf, one wallpaper per theme kept as `wallpaper-dark`/`wallpaper-light`), TazTerm theme `slitaz`/`slitaz-light`, sakura colors; pcmanfm is left alone; live reload |
| Sound | `pactl info` + `pactl list sinks`; without PulseAudio `amixer sget` on the control from `~/.config/cocon/ctrl.conf` (`[sound] control=`), else Master, else PCM, first card that answers | slider sets volume + unmutes (debounced 400 ms, `set-sink-mute 0` first, `amixer sset <control> N% unmute` on ALSA); ALSA only, a flat selector after the value picks the control when the card has several outputs (playback volume + mute, Master and PCM always listed; saved in ctrl.conf); speaker button opens `alsamixer` through the `terminal` wrapper (TazTerm by default), xterm fallback; right-click toggles mute |
| Brightness | `/sys/class/backlight/*` (type firmware > platform > raw; row hidden if none) | written to sysfs as group `video` (udev rule shipped with the package), no root fallback (debounced 400 ms, 5% floor) |
| Packages / System / Monitor | `spk-gui.desktop` / `trame-gui.desktop` / `cocon-mon.desktop` present (button hidden if not) | launch the `.desktop` entry (`tazbox su spk-gui` / `trame-gui` / `cocon-mon`) |
| Battery/Network/Memory | sysfs `power_supply` (first system battery); default route (`/proc/net/route`) → IPv4 of that iface, tooltip Wi-Fi ESSID or `Wired` + sysfs `speed`, else `Offline`; `/proc/meminfo` (MemTotal − MemAvailable) | display only (battery box hidden without one); the daemon notifies at 15 % and 5 % on battery (org.freedesktop.Notifications, kept on screen until AC) and runs `cocon-logout halt` at 3 % (5 s dialog to cancel); `COCON_CTRL_TEST_BAT=PCT` fakes the level, the halt then runs `--dry-run` |
| Lock (square tile, when cocon-lock is installed) | — | hides the dropdown, then `cocon-lock` |
| Log Out / Restart / Shut Down | — | `cocon-logout exit|reboot|halt` (5 s confirm) |

Privileged bits run `/usr/libexec/cocon-ctrl-helper` (plain word
arguments only) through `cocon-su`: doas, no password for admins with
the default `/etc/doas.conf` nopass rule, root password otherwise. Without
cocon-su: `tazbox su` (root password dialog, or pkexec with ConsoleKit). No sudo: it is on none of the ISOs.
The helper also holds `suspend` (`trame power suspend`) and
`can-suspend` (no side effect, exit 0 when the kernel can suspend to
RAM) for cocon-logout, which runs them with `doas -n`: never a password
prompt, it could hide under a locked screen.
And `mount DEV [USER]` / `umount DEV` for the USB drives of cocon-files
(see `files/README.md`): a block name from `/sys/class/block`, USB only,
mounted `nosuid,nodev` in `/media/USER/LABEL`.

## Debug

```sh
COCON_CTRL_DEBUG=1 ./src/cocon-ctrl --quit   # backend states, no window shown
LC_ALL=C COCON_CTRL_DEBUG=1 ./src/cocon-ctrl --quit   # forced English locale
# Theme staging (keeps the real $HOME untouched):
mkdir -p /tmp/stage && cp -r ~/.config ~/.gtkrc-2.0 /tmp/stage/ 2>/dev/null
HOME=/tmp/stage COCON_CTRL_TEST_THEME=dark ./src/cocon-ctrl --quit
diff -r ~/.config/gtk-3.0 /tmp/stage/.config/gtk-3.0
```

## Translate

Source strings are **English** (`_()`, `N_()`, domain `cocon-ctrl`); `.desktop`
files carry inline `[fr]` keys. See `dash/README.md` for the workflow
(`make update-pot/check/install`, add codes to `LINGUAS`).

## Known issues (v1)

- **lxpanel trigger = single-click launchbar button**: explicit
  `image`/`tooltip`/`action` keys, installed by
  `stuff/cocon-ctrl-panel-setup`. Note: lxpanel logs `launchbar: desktop
  entry does not exist` for the id lookup (even though menu-cache has the
  entry) — non-fatal, the button fires.
  Always relaunch with `lxpanel -p slitaz` (bare `lxpanel` loads the
  wrong profile).
- **lxpanel batt colors via panel config, no rebuild**: the stock 0.10.1
  `batt` plugin already honors `ChargingColor1/2`, `DischargingColor1/2`,
  `BackgroundColor` keys — set all four to theme grays (`#cfcfcf`,
  `#b5b5b5`) in the `batt` Config block. Red-when-low still needs a code
  patch + recook (see `stuff/lxpanel-batt-gray.patch`, TODO).
- **Never leave backup/clone files inside `panels/`**: lxpanel loads every
  file there as a panel, so a `.bak` spawns a ghost duplicate bar
  overlapping the real one (clicks/screenshots then hit the wrong
  instance — hours lost on this). The helper backs up to
  `~/.config/lxpanel/slitaz/panel.bak-cocon-ctrl`, outside `panels/`.

## License

BSD (see ../LICENSE).
