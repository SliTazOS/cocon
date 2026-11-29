# lxtaz-edit

**Light text and code editor with a Markdown viewer** for the SliTaz
desktop. Part of the [lxtaz](../README.md) monorepo, GTK3 only, no
GtkSourceView, no WebKit.

Why: AI tools leave `.md` files everywhere, and reading them raw in
leafpad is painful; leafpad has no syntax colors, Beaver (GTK2, 2010) is
gone, and Geany is an IDE. lxtaz-edit is the small editor in between,
for humans and AI agents alike: it colors code, renders Markdown, and
follows a file that someone else (an agent, a build) is changing.

> **Status: the six milestones are coded, in test; the wok receipt
> comes with the first release.** This README describes what the code
> does.

```
edit/                     <- this tool (package + binary: lxtaz-edit)
├── src/
│   ├── lxtaz-edit.c      <- the whole program (C, gtk+3 only)
│   └── Makefile
├── data/
│   ├── lxtaz-edit.desktop
│   ├── syntax/           <- our nanorc files (BSD): sh (receipts too), c, markdown
│   ├── tools/            <- our action plugins (shell scripts)
│   ├── help/             <- user help in Markdown: help.md, help.<lang>.md
│   └── icons/hicolor/...
├── po/                   <- fr.po; tr.po and ko.po left empty for the translators
└── CHANGELOG.md
```

## Goals and limits

- One C file, gtk+3 and glib only, like the other lxtaz tools.
  Target: about 5 MiB PSS with one small file open in the session
  (`tools/lxtaz-mem.sh`), instant start. Milestone 1 alone in a bare
  Xvfb: 10 MiB PSS (5.6 anon), leafpad 8.4 (4.2 anon) in the same test.
  With milestone 2: 10.7 MiB with a plain text, 11.0 with a small
  script, 15.4 with a 205 KB C file colored. Milestone 3: 11.9 MiB
  with the SliTaz AGENTS.md in the view. Binary 250 KB with the six
  milestones.
- Plugins are **data or scripts, never `.so`**: a syntax is a nanorc
  file, an action is an executable. No ABI to keep, a plugin is written
  in minutes by a human or an agent.
- Not an IDE: no project tree, no build system, no completion engine,
  no terminal inside. Geany stays for that.

## Usage

```
lxtaz-edit [FILE[:LINE[:COL]]]...  open files in tabs (existing window if any)
lxtaz-edit -r FILE                 read only
lxtaz-edit -v FILE.md              open in the Markdown view
```

Single instance (GApplication): a second call opens its files as tabs
in the running window, relative paths from its own directory.

Keys: Ctrl+N / Ctrl+T new tab, Ctrl+O open, Ctrl+S save, Ctrl+Shift+S
save as, Ctrl+W close tab, Ctrl+Q quit, F1 help, Ctrl+Z / Ctrl+Shift+Z (Ctrl+Y)
undo / redo, Ctrl+F find, Ctrl+H replace (Tab from the find entry to
the replace entry), Ctrl+G / F3 next, Ctrl+Shift+G / Shift+F3 previous,
Ctrl+L go to line, Ctrl+/ comment, Ctrl+E Markdown view / source, F9
outline, F7 check, Shift+F7 format, F8 output panel, Ctrl+Shift+D
insert date, Ctrl+Tab / Alt+1..9 tabs.

## Editor (milestone 1)

- Tabs (GtkNotebook), New / Open / Save / Save As / Close, recent files,
  drag and drop, `FILE:LINE` on the command line (copied from a
  compiler or a cook log).
- Undo / redo: our own stack on `insert-text` / `delete-range`, grouped
  by word and by pause; the "unmodified" point is tracked so undoing
  back to the saved state clears the `*`.
- Find bar (Ctrl+F, incremental, case / regex toggles), replace
  (Ctrl+H), go to line (Ctrl+L).
- Line numbers in the left border window of the GtkTextView, current
  line highlight, auto-indent, tab width and tabs-or-spaces per syntax
  (nanorc `tabgives`), wrap toggle, monospace font from settings.
- Comment / uncomment the lines of the selection (Ctrl+/), from nanorc
  `comment`: added at the smallest indent of the block, removed when
  every non-blank line has it.
- Files: UTF-8; an invalid file falls back to ISO-8859-1 and is saved
  back in it (shown in the status bar). LF or CRLF kept as found, final
  newline kept. Saved through `g_file_replace` (atomic, mode kept).
- A file we cannot write opens read only, with an **Edit as root**
  button (`lxtaz-su lxtaz-edit FILE`).
- Status bar: line:column (click: go to line), syntax (click: pick
  another one), tab width, encoding, line ends, INS/OVR.

## Syntax engine (milestone 2)

The **nanorc format**, read by our own engine on GRegex.

Search order (first match by name wins, so a user file overrides a
system one):

1. `~/.config/lxtaz/edit/syntax/*.nanorc`
2. `/usr/share/lxtaz-edit/syntax/*.nanorc` (ours, in the package)
3. `/usr/share/nano/*.nanorc` and `extra/` (when nano is installed:
   ~40 more languages for free, no dependency)

Our package ships BSD files written from scratch (nano's are GPL-3):
`sh.nanorc` (sh, ash, bash, wok receipts with the cook variables and
functions, `/etc/init.d`, `/etc/slitaz/*.conf`) and `c.nanorc` (C, C++,
GLib and GTK types). They override nano's `sh` and `c`. Later, the
languages nano lacks or colors badly: desktop/ini/conf...

Directives: `syntax` (name + filename regexes), `header` (first line,
shebang), `comment`, `tabgives`, `linter` and `formatter` (read, used in
milestone 5), `color` / `icolor` with one or more regexes, and
`start="..." end="..."` regions over several lines. Ignored: `magic` (no
libmagic), `include`, `extendsyntax`. Colors: `[bold,][italic,]fg[,bg]`,
nano's 16 names with `bright`/`light`, the nano 7 names (`orange`,
`mint`, `crimson`...) and `#rgb`. The `default` syntax is not used.

Writing a syntax: copy one to `~/.config/lxtaz/edit/syntax/`, edit, and
reopen the file. `LXTAZ_EDIT_DEBUG=1` prints the rules and styles read
and any regex that does not compile. Every nano file of nano 9 loads
but one objc rule (an unbalanced parenthesis that glibc tolerates).

Engine:

- Regex translation POSIX ERE (GNU) to PCRE: `\<` to `\b(?=\w)`, `\>` to
  `\b(?<=\w)`, `` \` `` / `\'` to `\A` / `\z`, a backslash inside
  `[...]` is a literal one (`[^"\]`), `[[:class:]]` kept. Syntaxes are
  indexed at start (name, file regexes, headers), their rules compiled
  the first time a file uses them.
- nano semantics: rules paint in file order, **the last one wins**. Each
  line is painted into a byte array of color indexes, then applied as
  runs of GtkTextTags: one tag per color, so the buffer holds 16 tags,
  not one per rule.
- Multi-line regions: each line keeps a bit mask of the regions open
  at its start (64 regions per syntax at most), shifted with the text
  on every insert or delete. An edit recolors from its line and stops
  once past the changed lines when a line ends in the same state as
  before. Checked against a full recolor by random edits.
- Work runs in an idle handler by 8 ms slices, from the top: 5500 lines
  of C in 370 ms, 2 MB in 3.8 s, the window responsive all along. Lines
  over 20000 bytes (minified files) stay plain.
- Colors: nano names map to a palette with a light and a dark variant,
  chosen from the text color of the theme; a background is drawn
  translucent. The find marks stay above the syntax colors.

## Markdown viewer (milestone 3)

A `.md` file opens in the **view**; Ctrl+E (or the View / Edit button
of the header bar) switches to the source and back, at the same
heading. `FILE.md:LINE` opens the source at that line. The view is a
second, read-only GtkTextView filled with tags (no HTML, no WebKit), so
text stays selectable, copyable and searchable (Ctrl+F finds in the
view, replace works in the source). Settings: `markdown-view=false` in
`edit.conf` opens the source first, `-v` forces the view.

- Our own line-based parser for what agents and humans write: ATX and
  setext headings, paragraphs and hard breaks, `**bold**` `*italic*`
  `` `code` `` `~~strike~~`, inline and reference links, autolinks and
  bare URLs, ordered / bullet / nested lists, task lists, block quotes
  (nested, with lists inside), rules, GFM tables with alignment, fenced
  and indented code, YAML front matter. Raw HTML is shown as is,
  footnotes as text. Not a CommonMark test-suite target: every `.md`
  of the SliTaz workspace (626 files) renders without error.
- Code blocks colored by the syntax engine (the fence info picks the
  syntax: a name, an alias like `bash` or `py`, else an extension),
  with a header line holding the language and a **Copy** button.
- Tables in monospace with aligned columns; wide tables and code lines
  do not wrap, the view scrolls sideways.
- Front matter as a small key/value box (SKILL.md, memory files).
- **Outline** pane (F9) with the headings, in both modes: click to jump.
- Task boxes ☐ / ☑ are clickable: the `[ ]` / `[x]` changes in the
  source (one undo step), the tab shows `*` until saved.
- Links: a relative text file (`.md` or other) opens in a tab, at its
  `#anchor` when given; `#anchor` alone jumps in the page; `http(s)`,
  `mailto` and other files go to the default application.
- Local images inline (GdkPixbuf, scaled to the width); remote ones as
  a link with their alt text.
- Our `markdown.nanorc` colors the source.

## Follow the file (milestone 4)

The AI-friendly part: an agent edits a file that is open.

- A GFileMonitor on every open file. Events are gathered for 200 ms,
  then the file is read and its md5 compared with the bytes last read
  or written: our own saves never count as a change.
- Tab unmodified: **reload in place**. A line diff (common head and
  tail, then a longest common subsequence of the middle, or the whole
  middle as one block past 4M line pairs) replaces only the lines that
  changed, so the cursor, the scroll and the colors of the other lines
  stay. The reload is **one undo step**: Ctrl+Z gives back the text
  before the agent's change.
- **Changed lines** get an amber background, which fades 3 s after the
  window is active on that tab (an agent working while you watch the
  terminal: the amber waits for you), and an amber mark in the line
  number gutter until the next reload or undo. Where lines were only
  removed, the line that follows is marked.
- Tab modified: an info bar *changed on disk*, **Reload** (takes the
  disk, your text stays one Ctrl+Z away) or **Keep Mine** (asks again
  only for a newer change).
- File removed or moved away: an info bar, the tab turns modified so
  closing asks; Ctrl+S writes it back. A file created again under the
  name is followed again.
- Viewer mode too: a `.md` rewritten by an agent re-renders in place,
  the heading on top of the view stays on top.

## Action plugins (milestone 5)

An action is an executable in `~/.config/lxtaz/edit/tools/` or
`/usr/share/lxtaz-edit/tools/` (a user file of the same name hides
ours). Its header comments declare it:

```sh
#!/bin/sh
# Name: Trim Trailing Spaces
# Input: selection          (selection | document | none)
# Output: replace           (replace | insert | panel | message | none)
# Key: <Ctrl><Alt>t         (optional)
# Syntax: sh c              (optional, else every syntax)
sed 's/[[:blank:]]*$//'
```

A value stops at two spaces, room for a comment as above.

- **Input** on stdin: `selection` is the selection, or the whole
  document when there is none; `document` always the whole buffer,
  saved or not; `none` nothing. Environment: `LXTAZ_EDIT_FILE` (empty
  when untitled), `LXTAZ_EDIT_LINE`, `LXTAZ_EDIT_COLUMN`,
  `LXTAZ_EDIT_SYNTAX`. The working folder is the file's.
- **Output**: `replace` the input (one undo step; on the whole document
  through the line diff of milestone 4, changed lines amber), `insert`
  at the cursor (the final newline dropped), `panel` the bottom pane,
  `message` the first line in the status bar, `none` nothing. A non-zero
  exit never edits: stdout and stderr go to the panel.
- The panel (F8, Escape closes it) makes `file:line[:col]`, `line:col`
  at a line start and `line N` clickable: `-` and `<stdin>` are the tab,
  so any linter fed on stdin works.
- One action at a time, async (GSubprocess), in its own process group:
  **Stop** in the panel, or 30 s, kills it with what it started.
- *Tools* in the menu lists the actions of the tab syntax, then *Output
  Panel*, *Open the Tools Folder* (created on demand) and *Reload the
  Tools* (after adding one).
- The nanorc `linter` and `formatter` of the syntax show up as **Check**
  (F7) and **Format** (Shift+F7), run on a copy of the buffer (the
  command + the copy's path, named after the tab in the output). Format
  reads the copy back and applies it as one undo step. Our `sh.nanorc`
  has `linter sh -n`.

Actions shipped: Trim Trailing Spaces, Sort Lines, Insert Date
(Ctrl+Shift+D), Pretty Print JSON (jq or python3), Align Markdown Table
(select the table), Diff with the Repository (hg or git), ShellCheck
(`sh -n` without it), Run in a Terminal (tazterm, lxterminal or xterm,
the window stays open), New Wok Receipt.

## Config (milestone 6)

`~/.config/lxtaz/edit.conf` (GKeyFile), written on every change:

- `[edit]`: `font`, `tab-width`, `spaces`, `wrap`, `line-numbers`,
  `outline`, `markdown-view`, `session`, `width`, `height`, `recent`.
- `[session]`: `files` (`path:line:col` list) and `current`, written on
  quit. With `session=true` (off by default), lxtaz-edit started
  without a file reopens them at their cursor.

*Preferences…* in the menu sets all of it, applied at once: font, tab
width, spaces, wrap, line numbers, Markdown view and outline, last
session. A page in lxtaz-prefs later, if it earns it.

The ☰ menu has no duplicates: Save As, Edit as Root | Find, Replace,
Go to Line | Toggle Comment, Tools | Preferences | Help, About.
Settings live in Preferences, the Markdown view in its header button
(Ctrl+E), the outline on F9, undo and redo in the context menu (Ctrl+Z,
Ctrl+Shift+Z), close and quit in the tab and window buttons (Ctrl+W,
Ctrl+Q).

## Help

*Help* (F1) opens the user guide, a Markdown page, in a read-only tab
in the view; F1 again comes back to it. Installed in
`/usr/share/doc/lxtaz-edit/`: `help.<lang>.md` for the first of the
user's languages that has one (`fr_FR`, then `fr`), else `help.md` in
English. A translator adds `data/help/help.<lang>.md`, no code to touch;
the help follows the English file, keep them in step when a feature
changes. Run from the repo, `data/help/` is used. Not in the recent
files nor in the saved session.

Menu entry *Text Editor* (`lxtaz-edit.desktop`, Utility / TextEditor)
with the MIME types of text, Markdown, C, shell, Python, JSON, XML,
HTML, CSS, patches and desktop files. Own icon in the lxtaz line: a
page with colored code lines and a SliTaz orange pencil on the dark
tile. Translations: `fr.po` ours, `tr.po` and `ko.po` empty for the
translators.

## Milestones

| # | Content | Done when |
|---|---------|-----------|
| 1 | Editor core | edits and saves files, undo, find, line numbers |
| 2 | nanorc engine + sh.nanorc, c.nanorc | wok receipts and lxtaz C sources colored, nano files load |
| 3 | Markdown viewer + outline | AGENTS.md, RELEASE-5.1.md and skills render readably |
| 4 | Follow the file | an agent edit shows up live with changed lines |
| 5 | Action plugins, linter / formatter | the shipped actions run |
| 6 | Prefs, fr.po, .desktop + MIME, icon, wok receipt | cooked natively and in the chroot, spk-add tested |

Release as for every lxtaz tool: hg push lxtaz, then `lxtaz-edit/receipt`
in the wok (`VERSION` = lxtaz rev, passed to `make VERSION=` for the
About dialog). Replacing leafpad on the ISOs is a
later decision, once it has lived on the desktop.

## Build

```
make -C src && make -C po
make -C src install DESTDIR=... PREFIX=/usr
make -C po install DESTDIR=... PREFIX=/usr
```

`make -C po update-pot` regenerates `lxtaz-edit.pot` (not tracked) from
the source, to merge into the `.po` files.

Run from the repo without installing: `src/lxtaz-edit FILE`. When
`/usr/share/lxtaz-edit` is missing, the syntax files are taken from
`data/` next to the binary; `LXTAZ_EDIT_DATADIR` points elsewhere.

Debug: `LXTAZ_EDIT_DEBUG=1` prints the syntax picked, regex compile
errors and action commands.
