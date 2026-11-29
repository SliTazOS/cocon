# LXTaz Edit help

LXTaz Edit is the text and code editor of the SliTaz desktop. It colors
code, shows Markdown files as a readable page (like this one) and
follows a file that another program is changing. Press **F1** at any
time to come back to this help.

## First steps

- **New** tab: the **+** button, Ctrl+N or Ctrl+T.
- **Open**: the *Open* button, Ctrl+O. Its arrow lists the recent files.
  You can also drop files on the window.
- **Save**: the *Save* button, Ctrl+S. *Save As…* (Ctrl+Shift+S) is in
  the ☰ menu.
- **Close** a tab with its ×, or Ctrl+W. Close the window with its ×,
  or Ctrl+Q: LXTaz Edit asks before losing unsaved changes.

A tab title with a `*` has unsaved changes. Undo and redo are in the
right-click menu, or Ctrl+Z and Ctrl+Shift+Z (Ctrl+Y). Undo goes back
to the saved state: the `*` goes away.

From a terminal:

```sh
lxtaz-edit notes.txt              # open a file
lxtaz-edit main.c:120             # open at line 120 (col: main.c:120:8)
lxtaz-edit -r /etc/fstab          # read only
lxtaz-edit -v README.md           # Markdown file in the view
```

Only one LXTaz Edit runs: a second call opens its files as new tabs in
the window already open.

## Tabs

- Switch tabs with Ctrl+Tab, or Alt+1 to Alt+9.
- Drag a tab to move it.
- New tabs are named *Untitled*, *Untitled 2*… until saved.
- With *Reopen the last files* in the preferences, LXTaz Edit started
  without a file reopens the files of the last session, at their line.

## Find and replace

- **Ctrl+F** opens the find bar: the search is done as you type, every
  match is highlighted. The *Match case* and *Regular expression* boxes
  (Alt+M, Alt+G) change how it searches.
- **Enter**, Ctrl+G or F3 goes to the next match, Shift+Enter,
  Ctrl+Shift+G or Shift+F3 to the previous one, Escape closes the bar.
- **Ctrl+H** finds and replaces: Tab moves from the find entry to the
  replace entry.
- **Ctrl+L** goes to a line. A click on *Ln, Col* in the status bar does
  the same.

## Code

- The colors follow the type of file: shell (and SliTaz receipts), C,
  Markdown, and about 40 more languages when nano is installed. A click
  on the syntax name in the status bar picks another one.
- **Ctrl+/** comments or uncomments the selected lines.
- New lines keep the indent. The Tab key inserts a tab or spaces, as set
  for the language or in the preferences.
- The status bar shows the tab width, the encoding (UTF-8, or ISO-8859-1
  for an old file, saved back the same way), the line ends (LF or CRLF,
  kept as found) and INS or OVR (the Insert key).

## Markdown

A `.md` file opens as a **page**: titles, lists, tables, links, images
and colored code blocks.

- **Ctrl+E**, or the *Edit* / *View* button of the title bar, switches
  between the page and the source text, at the same place.
- **F9** shows the outline: the list of titles, click to jump.
- The **Copy** button of a code block copies the code.
- Task boxes ☐ and ☑ can be clicked: the source changes, save to keep it.
- A link to another text file opens it in a tab; a web link opens the
  browser.
- The page text can be selected and searched with Ctrl+F.

## Files changed by another program

An AI agent, a build or another editor changes a file you have open:

- If you have no unsaved change, the tab reloads by itself. The changed
  lines get an **amber** background that fades once you have seen them.
  Ctrl+Z gives back the text from before the change.
- If you have unsaved changes, a bar asks: **Reload** takes the file
  from the disk (your text stays one Ctrl+Z away), **Keep Mine** keeps
  yours.
- If the file is removed or moved, a bar tells you; Ctrl+S writes it
  back.

## Tools

The *Tools* submenu of the ☰ menu runs small actions on the selection,
or on the whole document when nothing is selected:

| Tool | What it does |
|------|--------------|
| Trim Trailing Spaces | removes spaces at line ends |
| Sort Lines | sorts the lines |
| Insert Date | inserts the date (Ctrl+Shift+D) |
| Pretty Print JSON | indents JSON |
| Align Markdown Table | aligns the selected table |
| Diff with the Repository | shows the changes not committed (hg or git) |
| ShellCheck | checks a shell script |
| Run in a Terminal | runs the file in a terminal |
| New Wok Receipt | a receipt to start a SliTaz package |

Some tools only show up for their language. Their output goes to a panel
at the bottom (F8, Escape closes it): a `file:line` in it can be
clicked. **Stop** in the panel ends a tool that takes too long.

**F7** checks the file (*Check*) and **Shift+F7** formats it (*Format*)
when the language has a checker or a formatter: `sh -n` for shell
scripts.

A tool is a small script: *Open the Tools Folder* in the *Tools* menu,
add a script there, then *Reload the Tools*. The developer README
describes the format.

## Edit as root

A file you cannot write (in `/etc` for example) opens read only, with
an **Edit as Root** button. *Edit as Root* in the ☰ menu does the same
for the current file. LXTaz Edit asks for the password and opens the
file in a second window, with root rights. Close it as soon as you are
done.

## Preferences

*Preferences…* in the ☰ menu, applied at once:

- the font and the tab width;
- spaces instead of tabs, line wrap, line numbers;
- Markdown files opened as a page, the outline;
- reopen the last files.

They are kept in `~/.config/lxtaz/edit.conf`.

## Keys

| Key | Action |
|-----|--------|
| Ctrl+N, Ctrl+T | new tab |
| Ctrl+O | open |
| Ctrl+S | save |
| Ctrl+Shift+S | save as |
| Ctrl+W | close the tab |
| Ctrl+Q | quit |
| Ctrl+Z | undo |
| Ctrl+Shift+Z, Ctrl+Y | redo |
| Ctrl+F | find |
| Ctrl+H | find and replace |
| Ctrl+G, F3 | next match |
| Ctrl+Shift+G, Shift+F3 | previous match |
| Ctrl+L | go to line |
| Ctrl+/ | comment / uncomment |
| Ctrl+E | Markdown page / source |
| Ctrl+Shift+D | insert the date |
| Ctrl+Tab, Alt+1…9 | change tab |
| F1 | this help |
| F7 | check |
| Shift+F7 | format |
| F8 | output panel |
| F9 | outline |
