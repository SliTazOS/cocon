# lxtaz-mon

Friendly **system monitor** for SliTaz LXDE/Openbox: four live cards with
60-second graphs (processor, memory, network, disks) in a 2x2 grid, and a
**Processes** button that opens the list of the running applications.
Part of the [lxtaz](../README.md) monorepo. GTK3 only, everything is read
from `/proc` and `/sys`.

Made for users, not for `btop` fans: applications show with their menu
name and icon, all the processes of one application sit on one row
(Firefox and its 10 helpers = "Firefox (11)"), and ending one asks first.
Replaces `lxtask` (GTK3 too, but a raw process table only).

```
mon/                     <- this tool (package + binary: lxtaz-mon)
├── src/
│   ├── lxtaz-mon.c      <- the whole program (C, gtk+3 only)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo), fr.po
├── data/
│   ├── lxtaz-mon.desktop     <- menu entry (System)
│   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/lxtaz-mon.{svg,png}
└── CHANGELOG.md
```

## Build

```sh
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
cd src && make
cd ../po && make
```

Runtime deps: `gtk+3` — already present on SliTaz LXDE.

## Use

```sh
lxtaz-mon                   # open the monitor; a second launch raises it
```

- **Cards**: processor (total %, cores, package temperature, load),
  memory (used = total - available, swap), network (all interfaces but
  `lo`, received/sent), disks (whole disks only: no loop, zram, dm or
  partitions counted twice). Rate graphs scale themselves (1, 2, 5 x 10^n).
- **Processes** page (button, or `Ctrl+F` straight into its search):
  your applications and processes, sorted by CPU. CPU % is a
  share of the whole machine (all cores = 100 %). Tick **All processes**
  for the other users and the kernel threads. The search matches names
  and command lines. **End Process** (or `Delete`) sends SIGTERM after a
  confirmation, to the whole application on a group row.
  `/proc` is only scanned while this page shows; on opening, CPU % is
  the average since the previous visit.
- Keys: `Ctrl+F` search, typing in the list searches too, `Delete` end,
  `Esc` clears the search then goes back (`Alt+Left` too), `Ctrl+Q` quit.

## Grouping

One row per application **and** user, children = its processes (hidden
when there is only one):

1. A process matches a `.desktop` by argv[0] basename or `comm`, against
   each menu entry's `Exec` basename, desktop id and `StartupWMClass`.
   Hidden entries (`NoDisplay`) only own their id. Interpreters and
   wrappers (`sh`, `python3`, `env`...) never match by `Exec`.
2. Last resort: the first word of an entry's untranslated `Name=`
   (`firefox` -> "Firefox Web Browser" when the launcher is a script).
3. A process running the same binary as its parent (`/proc/pid/exe`)
   joins the parent's group: browser content processes.
4. Anything else groups by program name with a generic icon; kernel
   threads by their base name (`kworker/0:1H` -> `kworker`).

`.desktop` files are read once at startup.

## Debug

`LXTAZ_MON_DEBUG=1` prints the time spent per refresh (the number is the
process scan count) and, at the third scan, every group (`uid:key`, shown
name, process count). For ~280 processes: about 1 ms per second on the
graphs page, 5-6 ms with the Processes page shown; 24 MB RSS of which
19 MB shared GTK libraries (PSS 6.5 MB, 5 MB private).
