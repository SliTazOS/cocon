# lxtaz-image

Light **image viewer** for the LXTaz desktop, to grow into a simple
image editor (rotate, crop, pencil, plugins: see the milestones). Part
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
| F1, Ctrl+? | keyboard shortcuts window |
| Q, Ctrl+Q, Ctrl+W | quit |

Window: a GTK header bar like the other LXTaz tools. Open, previous and
next on the left; the name of the file with its place in the list, its
size in pixels and the zoom; fullscreen and the menu on the right.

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
zoom changes, the fullscreen and slideshow switches.

## Milestones

1. **Viewer** (done): folder walk, zoom, fullscreen, slideshow, trash.
2. Rotate, flip, crop, save (PNG, JPEG).
3. Select an area into a new image, color picker, pencil (color and
   width), undo.
4. Plugins: executables called with `in.png out.png`, the result is
   loaded back.
5. Release: wok receipt, default image viewer in slitaz-configs,
   gpicsview out of the flavors.
