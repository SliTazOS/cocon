# lxtaz-edit

**Light text and code editor with a Markdown viewer** for the SliTaz
desktop. Part of the [lxtaz](../README.md) monorepo, GTK3 only, no
GtkSourceView, no WebKit.

Why: AI tools leave `.md` files everywhere, and reading them raw in
leafpad is painful; leafpad has no syntax colors, Beaver (GTK2, 2010) is
gone, and Geany is an IDE. lxtaz-edit is the small editor in between,
for humans and AI agents alike: it colors code, renders Markdown, and
follows a file that someone else (an agent, a build) is changing.

> **Status: milestone 1 (editor core) coded, in test.** The rest of this
> README is still the spec; it becomes the user documentation as
> milestones land.

```
edit/                     <- this tool (package + binary: lxtaz-edit)
├── src/
│   ├── lxtaz-edit.c      <- the whole program (C, gtk+3 only)
│   └── Makefile
├── data/
│   ├── lxtaz-edit.desktop
│   ├── syntax/           <- our nanorc files (BSD): sh, c, markdown, receipt, diff...
│   ├── tools/            <- our action plugins (shell scripts)
│   └── icons/hicolor/...
├── po/                   <- fr.po; tr.po and ko.po left empty for the translators
└── CHANGELOG.md
```

## Goals and limits

- One C file, gtk+3 and glib only, like the other lxtaz tools.
  Target: about 5 MiB PSS with one small file open in the session
  (`tools/lxtaz-mem.sh`), instant start. Milestone 1 alone in a bare
  Xvfb: 10 MiB PSS (5.6 anon), leafpad 8.4 (4.2 anon) in the same test.
- Plugins are **data or scripts, never `.so`**: a syntax is a nanorc
  file, an action is an executable. No ABI to keep, a plugin is written
  in minutes by a human or an agent.
- Not an IDE: no project tree, no build system, no completion engine,
  no terminal inside. Geany stays for that.

## Usage

```
lxtaz-edit [FILE[:LINE]]...     open files in tabs (existing window if any)
lxtaz-edit -v FILE.md           open in viewer mode
lxtaz-edit -r FILE              read only
```

Single instance (GApplication `HANDLES_OPEN`): a second call opens its
files as tabs in the running window.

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
- Comment / uncomment selection (Ctrl+/), from nanorc `comment`.
- Files: UTF-8; an invalid file falls back to ISO-8859-1 and is saved
  back in it (shown in the status bar). LF or CRLF kept as found, final
  newline kept. Saved through `g_file_replace` (atomic, mode kept).
- A file we cannot write opens read only, with an **Edit as root**
  button (`lxtaz-su lxtaz-edit FILE`).
- Status bar: line:column, syntax name, encoding, line ends, INS/OVR.

## Syntax engine (milestone 2)

The **nanorc format**, read by our own engine on GRegex.

Search order (first match by name wins, so a user file overrides a
system one):

1. `~/.config/lxtaz/edit/syntax/*.nanorc`
2. `/usr/share/lxtaz-edit/syntax/*.nanorc` (ours, in the package)
3. `/usr/share/nano/*.nanorc` and `extra/` (when nano is installed:
   ~40 more languages for free, no dependency)

Our package ships BSD files written from scratch (nano's are GPL-3):
**sh and c first**, then markdown, receipt (sh + the wok variables and
functions), diff/patch, makefile, po, desktop/ini/conf. Only `default`
and the languages nano lacks or colors badly need more later.

Directives supported: `syntax` (name + filename regex), `header` (first
line, shebang), `magic` (ignored: no libmagic), `comment`, `tabgives`,
`linter`, `formatter`, `color` / `icolor` with one regex, and
`start="..." end="..."` regions over several lines. `include` and
`extendsyntax` are read in `~/.nanorc` style only if they are needed.

Engine:

- Regex translation POSIX ERE (GNU) to PCRE: `\<` to `\b(?=\w)`, `\>` to
  `\b(?<=\w)`, `[[:class:]]` kept (PCRE knows it). Compiled once per
  syntax, `G_REGEX_OPTIMIZE`, `icolor` = `G_REGEX_CASELESS`.
- nano semantics: rules paint in file order, **the last one wins**. Each
  line is painted into a byte array of color indexes, then applied as
  runs of GtkTextTags: one tag per color, so the buffer holds 16 tags,
  not one per rule.
- Multi-line regions: each line keeps the index of the region still open
  at its end. An edit recolors from its line and stops as soon as a
  line ends in the same state as before. Work runs in an idle handler
  by chunks, visible lines first: a 10 MB log stays responsive.
- Colors: nano names (`green`, `brightred`, `,green` background...) map
  to a palette with a light and a dark variant, chosen from the theme
  background like the other lxtaz tools (`prefer-dark`).

## Markdown viewer (milestone 3)

Ctrl+E toggles a `.md` tab between source (colored by markdown.nanorc)
and **view**. The view is a second, read-only GtkTextView filled with
tags (no HTML, no WebKit), so text stays selectable and copyable.

- Our own line-based parser for what agents and humans write: ATX and
  setext headings, paragraphs, `**bold**` `*italic*` `` `code` ``
  `~~strike~~`, links and autolinks, ordered / bullet / nested lists,
  task lists, block quotes, horizontal rules, GFM tables, fenced and
  indented code, YAML front matter (`---`). Raw HTML is shown as is.
  Not a CommonMark test-suite target.
- Code blocks colored by the same engine (the fence info string picks
  the syntax), with a **Copy** button anchored on the block.
- Tables laid out in monospace with aligned columns.
- Front matter shown as a small key/value box (SKILL.md, memory files).
- **Outline** side pane listing the headings, click to jump, also in
  source mode.
- Clickable task boxes: `[ ]` / `[x]` toggle in the source and save.
- Links: a relative `.md` (or any text file) opens in a tab, `#anchor`
  jumps to the heading, `http(s)` goes to `xdg-open`.
- Local images shown inline (GdkPixbuf, scaled to the width).

## Follow the file (milestone 4)

The AI-friendly part: an agent edits a file that is open.

- GFileMonitor on every open file.
- Tab unmodified: **reload silently**, keep cursor and scroll, and
  **highlight the changed lines** for a few seconds (line hash diff:
  common prefix and suffix, then per-line match), plus a marker in the
  line number gutter until the tab is focused.
- Tab modified: an info bar *Changed on disk: Reload / Keep mine*.
- File removed: info bar, the buffer stays.
- Works in viewer mode too: a `.md` rewritten by an agent re-renders in
  place, at the same heading.

## Action plugins (milestone 5)

An action is an executable in `~/.config/lxtaz/edit/tools/` or
`/usr/share/lxtaz-edit/tools/`. Its header comments declare it:

```sh
#!/bin/sh
# Name: Trim trailing spaces
# Input: selection          (selection | document | none)
# Output: replace           (replace | insert | panel | message | none)
# Key: <Ctrl><Alt>t         (optional)
# Syntax: sh c              (optional, else every syntax)
sed 's/[[:blank:]]*$//'
```

- Input goes on stdin (the selection, or the whole document when there
  is none and `Input: selection`). Environment: `LXTAZ_EDIT_FILE`,
  `LXTAZ_EDIT_LINE`, `LXTAZ_EDIT_COLUMN`, `LXTAZ_EDIT_SYNTAX`.
- Output: `replace` the input (one undo step), `insert` at the cursor,
  `panel` = a bottom pane, `message` = status bar.
- `file:line:` or `line:col:` patterns in the output (panel) become
  clickable, so any linter works.
- Run async (GSubprocess), with a timeout and a Stop button.
- Tools menu lists them, filtered by the tab syntax.
- nanorc `linter` and `formatter` show up as *Check* (F7) and
  *Format* without any script.

First actions shipped: trim trailing spaces, sort lines, insert date,
Markdown table align, JSON pretty print, `hg diff` of the file, `sh -n`
/ shellcheck when installed, new wok receipt template, send selection to
a terminal.

## Config (milestone 6)

`~/.config/lxtaz/edit.conf` (GKeyFile, `[edit]`): font, tab width,
spaces, wrap, line numbers, last session (open files and cursors),
window size. A small Preferences dialog, and later a page in
lxtaz-prefs if it earns it.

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
in the wok (`VERSION` = lxtaz rev). Replacing leafpad on the ISOs is a
later decision, once it has lived on the desktop.

## Build

```
make -C src
make -C src install DESTDIR=... PREFIX=/usr
```

Debug: `LXTAZ_EDIT_DEBUG=1` prints the syntax picked, regex compile
errors and action commands.
