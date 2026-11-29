# CHANGELOG — lxtaz-edit

## [Unreleased]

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
