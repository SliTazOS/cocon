# lxtaz-image

Light **image viewer and editor** for the LXTaz desktop: view, rotate,
flip, crop, pencil, color picker, plugins and save. Part
of the [lxtaz](../README.md) monorepo. GTK3; tested under Xorg, not yet
under Wayland. Replaces gpicsview.

It shows what gdk-pixbuf can load on the system: PNG, JPEG, GIF (played
when animated), SVG, BMP, TIFF, ICO, XPM, PNM, TGA... Nothing else to
install: the only runtime dependency is `gtk+3`.

```
image/                   <- this tool (package + binary: lxtaz-image)
├── src/
│   ├── lxtaz-image.c    <- the whole program (C, gtk+3)
│   └── Makefile
├── po/                  <- translations (gettext .po -> .mo): fr, tr, ko
├── data/
│   ├── lxtaz-image.desktop  <- menu entry (Graphics), MIME types
│   ├── plugins/             <- the plugins shipped (shell scripts)
│   └── icons/hicolor/{scalable,22x22,24x24,32x32,48x48}/apps/lxtaz-image.{svg,png}
└── CHANGELOG.md
```

## Build

```sh
sudo tazpkg get-install gtk+3-dev pkg-config gettext-tools
cd src && make
cd ../po && make
```

## Use

```sh
lxtaz-image                   # empty window: open or drop an image
lxtaz-image photo.jpg         # this image, then the others of its folder
lxtaz-image a.png b.png       # these images only
lxtaz-image ~/Images          # the images of a folder, by name
lxtaz-image -f photo.jpg      # start in fullscreen
lxtaz-image -s ~/Images       # start the slideshow
lxtaz-image --convert resize:50% in.jpg out.jpg   # no window, see Plugins
```

| Key, mouse | Action |
|------------|--------|
| Right, Space, Page Down, N | next image |
| Left, BackSpace, Page Up, P | previous image |
| Home / End | first / last image |
| + / -, mouse wheel | zoom in / out (the wheel zooms at the pointer) |
| 0 | best fit |
| 1 | normal size (100 %) |
| arrows, drag | move a zoomed image |
| F, F11, double click | fullscreen (black background, the cursor hides after 2 s) |
| S, F5 | slideshow |
| Escape | leave the slideshow and the fullscreen |
| Delete | move the image to the trash |
| right click | the menu (the way to everything in fullscreen) |
| Ctrl + mouse wheel, mouse back / forward buttons | previous / next image |
| Ctrl+O | open images |
| R / Shift+R | rotate right / left |
| H / V | flip horizontally / vertically |
| E, palette button | edit mode: the edit bar and its tools |
| M | selection tool: drag over the image |
| D | pencil |
| I | color picker |
| [ / ] | pencil width |
| Enter | crop to the selection |
| Ctrl+N | save the selection as a new image |
| Ctrl+C | copy the selection, else the image |
| Ctrl+Z | undo |
| Plugins (edit bar, menu) | run a plugin on the selection, else on the image |
| Escape | drop the selection |
| Ctrl+S | save over the file |
| Ctrl+Shift+S | save under another name |
| F1, Ctrl+? | keyboard shortcuts window |
| Q, Ctrl+Q, Ctrl+W | quit |

Window: a GTK header bar like the other LXTaz tools. Open, previous,
next and fullscreen on the left; the name of the file with its place in
the list, its size in pixels and the zoom; edit mode and the menu on
the right.

An image opens at best fit: shrunk to the window when bigger, never
enlarged. Photos are turned as the camera was held (EXIF). The list
goes around: next on the last image shows the first one. Files are
sorted by name with numbers in order (`img2` before `img10`), hidden
files left out.

Slideshow: goes fullscreen, next image every 5 seconds (menu: 3, 5, 10
or 30 s, kept in `~/.config/lxtaz/image.conf`, `[image] slideshow`; any
number of seconds can be written there). Escape leaves it.

The trash is the desktop one (LXTaz Files shows and restores it). There
is no question asked: nothing is deleted. On a disk without a trash
(`/tmp`, some USB keys) a message says so and the file stays.

## Editing

Rotate and flip work from the keyboard at any time. The **edit mode**
(E, or the palette button of the header bar) shows an edit bar under
the header bar, built on first use: a plain viewer never pays for it.
From left to right: the three tools, the pencil color and width,
rotate and flip, Crop, New Image and Plugins, undo and
save (the size of the selection and the color picked show in the
header bar). The middle button moves a zoomed image whatever the tool, and a
double click no longer goes fullscreen.

The tools work with the left button:

- **Selection** (M): drag a rectangle, the rest of the image dims and
  the header bar shows its size. Crop, or Enter, keeps it only. New Image, or
  Ctrl+N, saves it as a file of its own (`name-part.png` proposed) and
  adds it to the list after the image; the image and the selection
  stay, to take several parts in a row. Ctrl+C copies it.
- **Pencil** (D): draws round lines in the color and width of the bar
  (1 to 200 image pixels, `[` and `]`). No layers, no text.
- **Color picker** (I): a click, or a drag, takes the color under the
  pointer for the pencil, shows its `#rrggbb` in the header bar and copies
  that text to the clipboard.

Undo (Ctrl+Z) goes back one edit, a whole pencil stroke counting as
one: up to 10 steps within 128 MB of images, and always the last one.
The pencil color and width are kept in `image.conf` (`pencil-color`,
`pencil-width`).

A changed image has a `*` before its name. Nothing is written until
you save: Ctrl+S writes over the file, Ctrl+Shift+S asks for a name,
and the new file joins the list right after the original. The type
follows the name: `.png`, `.jpg` (quality 90, transparent parts on
white), or another type gdk-pixbuf writes (BMP, TIFF, ICO). A type that
can only be read (GIF, SVG...) is saved as PNG under a new name.
Leaving a changed image (next image, open, quit) asks: save, discard
or cancel. Revert (menu) loads the file again.

Limits: saving a JPEG encodes it again and drops its EXIF data (the
orientation is already applied to the pixels). An animated GIF keeps
the frame shown once edited. Each undo step is a full copy of the
image: a 24 megapixel photo keeps one step only. No redo.

## Plugins

A plugin is an executable in `~/.config/lxtaz/image/plugins/` or
`/usr/share/lxtaz-image/plugins/` (a user file of the same name hides
ours), any language. It is called with two paths, and the answer to its
question when it asks one:

```sh
#!/bin/sh
# Name: Pixelate
# Name[fr]: Pixelliser            (optional, the language of the session)
# Ask: Size of the squares, in pixels   (optional: asked before the run, Ask[fr] too)
# Default: 12                     (optional: the answer proposed)
# Key: <Ctrl><Alt>p               (optional)
exec lxtaz-image --convert "pixelate:${3:-12}" "$1" "$2"
```

A value stops at two spaces, room for a comment as above. Without a
`Name` the file name is used.

- `$1` is a PNG to read: the **selection** when there is one, else the
  whole image. `$2` is the PNG to write. `$3` is the answer.
- A result of the size of the selection goes back in its place (the
  selection stays, to run another plugin on it); any other result
  becomes the image. One undo step either way, nothing is saved.
- No `$2` written: the first line printed is shown in a message, for a
  plugin that only measures or reports.
- A non-zero exit changes nothing and shows what the plugin wrote on
  stderr.
- Environment: `LXTAZ_IMAGE_FILE` (the file of the image),
  `LXTAZ_IMAGE_SELECTION` (`x y width height`, empty without one). The
  working folder is the image's.
- The window waits while a plugin runs; after half a second a message
  offers to cancel it.

*Plugins* is in the edit bar and in the menu: the plugins by name (an
ellipsis when they ask something), *Open the Plugins Folder* (created
on demand) and *Reload the Plugins* (after adding one).

Plugins shipped: Grayscale, Invert Colors, Pixelate (select a face, a
name or a password first), Resize (a width in pixels or a percentage).
They need nothing installed: they call `lxtaz-image --convert`, a mode
without window (no display needed) that scripts can use too:

```sh
lxtaz-image --convert gray in.jpg out.png
lxtaz-image --convert invert in.png out.png
lxtaz-image --convert pixelate:12 in.png out.png
lxtaz-image --convert resize:800 photo.jpg small.jpg    # width in pixels
lxtaz-image --convert resize:50% photo.jpg small.jpg
```

With ImageMagick installed a plugin is one line, for example
`convert "$1" -blur 0x6 "$2"`.

## How it works

One image in memory at a time, as a cairo surface: 4 bytes per pixel,
so about 100 MB for a 24 megapixel photo, given back when the next
image comes. While it loads, the gdk-pixbuf copy is there too (3 bytes
per pixel). Images over 16384 pixels a side are loaded scaled down.

Only the visible part is scaled, into a buffer of the size on screen,
and that buffer goes to the display. Painting the image itself (or
making it with `gdk_cairo_surface_create_from_pixbuf()`) puts a full
copy in cairo's X shared memory pool, which is never given back:
measured 187 MB kept after closing a 24 megapixel photo, 5 MB now.
A shrunk image is scaled fast first, then with the good filter 120 ms
after the last zoom or move. Above 200 % the pixels are shown as they
are.

Debug: `LXTAZ_IMAGE_DEBUG=1` prints each file loaded with its size, the
zoom changes, the fullscreen and slideshow switches, each edit with the
new size and each save.

## Milestones

1. **Viewer** (done): folder walk, zoom, fullscreen, slideshow, trash.
2. **Rotate, flip, crop, save** (done): edit mode, selection, PNG and
   JPEG, unsaved changes asked.
3. **Selection as a new image, color picker, pencil, undo** (done).
4. **Plugins** (done): executables called with `in.png out.png`, four
   shipped, `--convert` mode for them and for scripts.
5. Release: wok receipt, default image viewer in slitaz-configs,
   gpicsview out of the flavors.
