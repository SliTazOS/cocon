# CHANGELOG — cocon-image

## First release (2026-11-30)

- LXTaz is now **Cocon**: lxtaz-image becomes cocon-image (binary, ids, icons,
  paths, config in `~/.config/cocon`). Entries below keep the old name.
- Milestone 1, the viewer (user request: an image viewer in the LXTaz
  style, gpicview does not fit the desktop). Opens files and folders,
  walks the images of the folder of a single file (sorted by name,
  numbers in order), header bar with open, previous, next, fullscreen
  and the menu; the same menu on right click.
- Zoom: best fit by default (never enlarged), wheel at the pointer,
  + - 0 1, drag or arrows to move a zoomed image. Ctrl + wheel:
  previous or next image.
- Fullscreen (F, F11, double click) on black, cursor hidden after 2 s.
  Slideshow (S, F5, `-s`): 3, 5, 10 or 30 s, kept in image.conf.
- Animated GIFs play. EXIF orientation applied. Delete moves the image
  to the trash. Drag and drop, `-f` to start in fullscreen.
- Memory: the image is a plain cairo surface filled from the pixbuf by
  hand and only a screen-size buffer goes to the display; both keep the
  image out of cairo's X shared memory pool, which is never freed
  (187 MB left after a 24 megapixel photo, 5 MB now). mallopt keeps
  big blocks out of the heap.
- Milestone 2, first edits. R / Shift+R rotate, H / V flip, from the
  keyboard at any time; pixel for pixel on the cairo surface (checked
  against ImageMagick: no pixel differs).
- Edit mode (E, pencil button): an edit bar built on first use, the
  left button drags a selection shown with the rest dimmed and its size
  in the bar, the middle button moves the image. Crop (button, Enter)
  keeps the selection.
- Save: Ctrl+S over the file, Ctrl+Shift+S under another name (added to
  the list); type from the name, PNG and JPEG (quality 90, transparency
  on white) and what else gdk-pixbuf writes; encoded in memory then
  written in one go. A changed image shows `*`, and leaving it asks to
  save, discard or cancel. Revert loads the file again.
- Milestone 3, tools and undo. The edit bar gets three tools for the
  left button: selection (M), pencil (D) with its color and width
  (1 to 200 pixels, `[` `]`) kept in image.conf, color picker (I) that
  sets the pencil color and puts `#rrggbb` in the bar and the
  clipboard. The tool in use is highlighted.
- New Image (Ctrl+N): the selection saved as a file of its own, added
  to the list, the image and the selection stay. Ctrl+C copies the
  selection, else the image, to the clipboard.
- Undo (Ctrl+Z, bar button): 10 steps within 128 MB, the last one
  always kept; a pencil stroke is one step; a rotate or a crop keeps
  the old image itself, no copy. The `*` follows the undo.
- The header bar button of the edit mode is now a palette, the pencil
  icon is the pencil tool. Revert moved to the menu.
- Milestone 4, plugins: executables in `~/.config/lxtaz/image/plugins/`
  or `/usr/share/lxtaz-image/plugins/`, called with `IN.png OUT.png`
  and the answer to an optional question (`Name`, `Name[fr]`, `Ask`,
  `Default`, `Key` header comments). They get the selection when there
  is one: a result of the same size goes back in its place, any other
  becomes the image, one undo step. Errors show stderr, a slow plugin
  can be cancelled, the window waits meanwhile. Plugins menu in the
  edit bar and the main menu, with the folder and a reload.
- `lxtaz-image --convert OP IN OUT` (gray, invert, pixelate:SIZE,
  resize:WIDTH or PERCENT%): no window, no display, so the four plugins
  shipped (Grayscale, Invert Colors, Pixelate, Resize) need nothing
  installed, and scripts can use it.
- The size of the selection and the color picked moved from the edit
  bar to the header bar, the width field is narrower: the bar fits a
  900 pixel window in French with the Plugins button.
- French translation; tr and ko left to their translators.
- Polish before the release: icon in the LXTaz colors (orange frame),
  menu without what already has a button (right click in fullscreen
  adds previous, next and leave), keyboard shortcuts window redone in
  two aligned columns.
