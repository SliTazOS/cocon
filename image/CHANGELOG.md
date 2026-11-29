# CHANGELOG — lxtaz-image

## Unreleased (2026-11-29)

- Milestone 1, the viewer (user request: an image viewer in the LXTaz
  style, gpicsview does not fit the desktop). Opens files and folders,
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
- French translation; tr and ko left to their translators.
