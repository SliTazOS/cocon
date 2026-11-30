# CHANGELOG — cocon-edit

## [Unreleased]
- LXTaz is now **Cocon**: lxtaz-edit becomes cocon-edit (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.

- ☰ menu without duplicates, 10 entries: Wrap Lines, Line Numbers and
  Outline are in Preferences (outline also on F9), Markdown View in the
  header button (Ctrl+E), Undo/Redo in the context menu (Ctrl+Z).

- Help (F1): a user guide in Markdown, English and French, in
  /usr/share/doc/lxtaz-edit, opened read only in the view; translators
  add help.<lang>.md. About dialog. Close Tab and Quit leave the menu
  (tab and window buttons, Ctrl+W, Ctrl+Q).

- Preferences dialog: wider, more air, the checks in three groups
  (editing, Markdown, session).

- New tabs take the lowest free "Untitled N": numbers come back when
  tabs close instead of growing all session long.

- Markdown view: the Copy button of a code block takes the theme accent
  (outline, hover), it no longer looks like the code; half a line with
  no background after a code block or the front matter, so the next
  paragraph no longer touches the box.

## 1.0 (2026-11-28, unreleased)

- New tool: a light GTK3 text and code editor for humans and AI agents,
  tabs, single instance, `FILE:LINE:COL` on the command line.
- Own undo stack, find and replace with regex, auto-indent, block
  indent, comment toggle, line numbers, Latin-1 and CRLF kept.
- Syntax colors from nanorc files (ours: sh with the wok receipts, C,
  Markdown; then nano's), incremental and in the background.
- Markdown viewer (Ctrl+E): headings, lists, tasks to tick, quotes,
  tables, code blocks colored with a Copy button, links to anchors and
  other files, front matter, an outline pane (F9).
- Follows open files: a change on disk reloads the tab in place through
  a line diff, one undo step, changed lines in amber; info bars when the
  tab has unsaved changes or the file is gone.
- Action plugins: executables with a comment header in
  `~/.config/lxtaz/edit/tools/`, a Tools menu by syntax, an output panel
  with `file:line` links, Stop and a timeout; nanorc linter and
  formatter as Check (F7) and Format (Shift+F7). Nine actions shipped.
- Preferences dialog, last session (optional), menu entry with MIME
  types, own icon, French translation, empty tr/ko for the translators.
