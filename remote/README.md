# cocon-remote

**Remote terminal and file copy over SSH** for the SliTaz desktop: a list
of saved servers, then Open Terminal, Send Files, Send Folder or
Download. Part of the [cocon](../README.md) monorepo, GTK3 only
(server tile from cocon-icons, `network-server` of the theme without it).

Replaces `tazbox ssh` and `scp-box` (two yad forms from slitaz-tools).

```
remote/                  <- this tool (package + binary: cocon-remote)
├── src/
│   ├── cocon-remote.c   <- the whole program (C, ~600 lines, gtk+3 only)
│   └── Makefile
├── po/                  <- translations (fr.po; tr.po and ko.po for the translators)
├── data/
│   ├── cocon-remote.desktop  <- menu entry (Internet)
│   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/cocon-remote.{svg,png}
└── CHANGELOG.md
```

## Usage

```
cocon-remote                       open the window, last server selected
cocon-remote [user@]host[:port]    prefill the form
```

- **Open Terminal** (or Enter in the Host field): `ssh` in a terminal.
  The window closes with the session, and stays open on a failure to
  show why.
- **Send Files / Send Folder**: pick local files or a folder, they go to
  *Remote path* (empty = remote home) with `scp -r`.
- **Download**: *Remote path* is the remote file or folder, a folder
  chooser gives the local destination.
- Copies always end on *Press Enter to close*, to read the result.

The password, when the server asks one, is typed in the terminal: ssh
and scp ask it themselves, cocon-remote never sees or stores it.

## How

- Works with dropbear (`ssh` = `dbclient`) and openssh: only `-p`/`-P`,
  `-i` and `-r` are used. *Options* goes as is to ssh and scp
  (`-o ConnectTimeout=5`, `-X` with openssh...).
- Terminal: the one of Cocon Files (`~/.config/cocon/files.conf`
  `[files] terminal`), else the SliTaz `terminal` wrapper.
- The command is written to a small script in `$XDG_RUNTIME_DIR` (0700)
  and given to `terminal -e` as one word: the wrapper splits `-e`
  arguments, so quoted paths with spaces only survive inside a script.
  The script removes itself first.
- Servers: `~/.config/cocon/remote.conf` (0600), one group per
  `user@host[:port]` with `host`, `user`, `port`, `key`, `options`,
  `path`; saved on each connection or copy, newest first, 30 kept.
  On first run, the hosts of scp-box (`~/.config/scpbox/hosts`) are
  imported.
- Debug: `COCON_REMOTE_DEBUG=1` prints each script path and command.

## Build

```sh
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
make -C src && make -C po
sudo make -C src install && sudo make -C po install
```
