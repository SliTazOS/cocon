/* lxtaz-image — light image viewer and editor for the SliTaz LXTaz desktop
 * (GTK3).
 *
 * Shows the image formats gdk-pixbuf can load on the system (PNG, JPEG,
 * GIF with animation, SVG, BMP, TIFF...), nothing else to install. Opened
 * on one file, it walks the other images of the same folder.
 *
 * Usage:
 *   lxtaz-image [FILE|FOLDER...]   show the images
 *   lxtaz-image -f FILE            start in fullscreen
 *   lxtaz-image -s FOLDER          start the slideshow
 *
 * Keys: Right/Space/PageDown next, Left/BackSpace/PageUp previous (the
 * arrows move a zoomed image instead), Home/End first/last, + - zoom,
 * 0 best fit, 1 normal size, F or F11 or double click fullscreen, S or
 * F5 slideshow, Escape leave them, Delete move to the trash, Ctrl+O
 * open, F1 keyboard shortcuts, Q or Ctrl+Q quit. Wheel: zoom at the
 * pointer, with Ctrl previous/next image; drag: move a zoomed image;
 * right click: the menu.
 *
 * Editing: R / Shift+R rotate, H / V flip, E the edit mode (an edit bar,
 * the left button drags a selection, the middle one moves the image),
 * Enter crops to the selection, Ctrl+S saves over the file, Ctrl+Shift+S
 * under another name; the type follows the name (PNG, JPEG at quality
 * 90, what gdk-pixbuf writes). Edits work on the cairo surface itself,
 * pixel for pixel.
 *
 * How: one image in memory at a time, as a cairo surface (4 bytes per
 * pixel, the gdk-pixbuf copy is freed once converted). Only the visible
 * part is scaled, into a buffer of the size on screen, and that buffer is
 * what goes to the display: painting the image itself would make cairo
 * keep a second copy of it in X shared memory. A shrunk image is scaled
 * fast first, then with the good filter 120 ms after the last move.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "lxtaz-image"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID      "org.slitaz.lxtaz.image"
#ifndef VERSION
#define VERSION     "dev"
#endif
#define WIN_W       900
#define WIN_H       640
#define ZOOM_STEP   1.25
#define ZOOM_MAX    16.0
#define ZOOM_MIN    0.02
#define MAX_SIDE    16384       /* bigger images are loaded scaled down */
#define REFINE_MS   120         /* good scaling after the last zoom/move */
#define HIDE_MS     2000        /* fullscreen: the cursor fades out */

/* ---------- state ---------- */

static GtkApplication *app;
static GtkWidget *win, *hbar, *vbox, *area, *btn_prev, *btn_next;
static GtkWidget *toolbar, *lbl_sel;    /* edit mode, built on first use */
static GMenuModel *menu_model;

static GPtrArray *list;          /* image paths */
static int cur = -1;             /* index in list of the one shown */

static cairo_surface_t *img;     /* the image, full size */
static int img_w, img_h;
static gboolean img_scaled;      /* loaded smaller than the file (MAX_SIDE) */
static gchar *load_err;          /* why img is NULL */
static GdkPixbufAnimation *anim; /* animated images only */
static GdkPixbufAnimationIter *anim_iter;
static guint anim_timer;

static gboolean fit = TRUE;      /* best fit, never above 100 % */
static double zoom = 1;          /* used when !fit */
static double scroll_x, scroll_y;/* top left of the view in a zoomed image */
static cairo_surface_t *view;    /* the visible part, as shown on screen */
static int view_x, view_y;       /* its place in the area */
static gboolean view_dirty = TRUE;
static guint refine_timer, title_idle;

static gboolean is_fullscreen, dragging;
static double drag_x, drag_y, drag_sx, drag_sy, wheel_acc;
static guint hide_timer, slide_timer;
static int slide_secs = 5;
static gboolean slide_full;      /* the slideshow went fullscreen itself */
static gboolean opt_full, opt_slide;

static gboolean editing;         /* edit mode */
static gboolean modified;        /* img differs from the file */
static gboolean sel_on, sel_drag;/* selection, in image pixels */
static int sel_x, sel_y, sel_w, sel_h, sel_ax, sel_ay;
static gboolean cursor_hidden;

static void show_index(int i);
static void slideshow_set(gboolean on);
static gboolean leave_ok(void);
static void draw_selection(cairo_t *cr);

static gboolean dbg(void) {
    static int d = -1;
    if (d < 0) d = g_getenv("LXTAZ_IMAGE_DEBUG") != NULL;
    return d;
}

/* ---------- file list ---------- */

/* Extensions of the gdk-pixbuf loaders installed, lower case */
static gboolean ext_ok(const char *path) {
    static GHashTable *exts;
    if (!exts) {
        exts = g_hash_table_new(g_str_hash, g_str_equal);
        GSList *fmts = gdk_pixbuf_get_formats();
        for (GSList *l = fmts; l; l = l->next) {
            gchar **e = gdk_pixbuf_format_get_extensions(l->data);
            for (int i = 0; e[i]; i++) g_hash_table_add(exts, e[i]);
            g_free(e);          /* the strings stay in the table */
        }
        g_slist_free(fmts);
    }
    const char *dot = strrchr(path, '.');
    if (!dot || strchr(dot, '/')) return FALSE;
    gchar *low = g_ascii_strdown(dot + 1, -1);
    gboolean ok = g_hash_table_contains(exts, low);
    g_free(low);
    return ok;
}

static int cmp_names(gconstpointer a, gconstpointer b) {
    gchar *ka = g_utf8_collate_key_for_filename(*(const char **)a, -1);
    gchar *kb = g_utf8_collate_key_for_filename(*(const char **)b, -1);
    int r = strcmp(ka, kb);
    g_free(ka);
    g_free(kb);
    return r;
}

/* Images of a folder sorted by name (2 before 10), hidden files left
 * out; `keep` (a file name) is taken whatever its extension. */
static void add_folder(GPtrArray *out, const char *dir, const char *keep) {
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return;
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    const char *n;
    while ((n = g_dir_read_name(d))) {
        if (keep && !strcmp(n, keep)) { g_ptr_array_add(names, g_strdup(n)); continue; }
        if (n[0] == '.' || !ext_ok(n)) continue;
        gchar *p = g_build_filename(dir, n, NULL);
        if (!g_file_test(p, G_FILE_TEST_IS_DIR)) g_ptr_array_add(names, g_strdup(n));
        g_free(p);
    }
    g_dir_close(d);
    g_ptr_array_sort(names, cmp_names);
    for (guint i = 0; i < names->len; i++)
        g_ptr_array_add(out, g_build_filename(dir, g_ptr_array_index(names, i), NULL));
    g_ptr_array_unref(names);
}

/* New list from the command line, the dialog or a drop (takes `paths`).
 * One file: the images of its folder, starting on it. */
static void open_paths(GPtrArray *paths) {
    if (!leave_ok()) {
        g_ptr_array_unref(paths);
        return;
    }
    GPtrArray *l = g_ptr_array_new_with_free_func(g_free);
    int start = 0;
    if (paths->len == 1 && !g_file_test(g_ptr_array_index(paths, 0), G_FILE_TEST_IS_DIR)) {
        const char *p = g_ptr_array_index(paths, 0);
        gchar *dir = g_path_get_dirname(p), *base = g_path_get_basename(p);
        add_folder(l, dir, base);
        for (guint i = 0; i < l->len; i++) {
            gchar *b = g_path_get_basename(g_ptr_array_index(l, i));
            if (!strcmp(b, base)) start = i;
            g_free(b);
        }
        if (!l->len) g_ptr_array_add(l, g_strdup(p));   /* unreadable folder */
        g_free(dir);
        g_free(base);
    } else {
        for (guint i = 0; i < paths->len; i++) {
            const char *p = g_ptr_array_index(paths, i);
            if (g_file_test(p, G_FILE_TEST_IS_DIR)) add_folder(l, p, NULL);
            else g_ptr_array_add(l, g_strdup(p));
        }
    }
    g_ptr_array_unref(paths);
    if (!l->len) {              /* folders without images: keep the view */
        g_ptr_array_unref(l);
        return;
    }
    if (list) g_ptr_array_unref(list);
    list = l;
    show_index(start);
}

/* ---------- image ---------- */

/* The buffer no longer matches the image, the zoom or the position */
static void view_invalidate(void) {
    view_dirty = TRUE;
    if (area) gtk_widget_queue_draw(area);
}

static void view_drop(void) {
    if (refine_timer) g_source_remove(refine_timer);
    refine_timer = 0;
    g_clear_pointer(&view, cairo_surface_destroy);
    view_dirty = TRUE;
}

static void image_free(void) {
    view_drop();
    if (anim_timer) g_source_remove(anim_timer);
    anim_timer = 0;
    g_clear_object(&anim_iter);
    g_clear_object(&anim);
    g_clear_pointer(&img, cairo_surface_destroy);
    g_clear_pointer(&load_err, g_free);
    img_w = img_h = 0;
    img_scaled = FALSE;
    modified = sel_on = sel_drag = FALSE;
}

/* Pixbuf pixels (RGB or RGBA bytes) into a plain cairo image surface.
 * Not gdk_cairo_surface_create_from_pixbuf(): under X11 its surface
 * lives in cairo's shared memory pool, which is never given back (a
 * 24 megapixel photo left 94 MB behind once closed). */
static cairo_surface_t *surface_from_pixbuf(GdkPixbuf *pb) {
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    int n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
    const guchar *src = gdk_pixbuf_get_pixels(pb);
    cairo_surface_t *s = cairo_image_surface_create(
        n == 4 ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) return s;
    guchar *dst = cairo_image_surface_get_data(s);
    int ds = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; y++) {
        const guchar *p = src + (gsize)y * rs;
        guint32 *q = (guint32 *)(dst + (gsize)y * ds);
        if (n == 3) {
            for (int x = 0; x < w; x++, p += 3)
                q[x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
        } else {                /* cairo wants the colors times alpha */
            for (int x = 0; x < w; x++, p += 4) {
                guint a = p[3];
                q[x] = a << 24 | ((p[0] * a + 127) / 255) << 16 |
                       ((p[1] * a + 127) / 255) << 8 | ((p[2] * a + 127) / 255);
            }
        }
    }
    cairo_surface_mark_dirty(s);
    return s;
}

/* The surface takes over; the caller still owns the pixbuf */
static gboolean set_surface(GdkPixbuf *pb) {
    cairo_surface_t *s = surface_from_pixbuf(pb);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(s);
        return FALSE;
    }
    g_clear_pointer(&img, cairo_surface_destroy);
    img = s;
    img_w = gdk_pixbuf_get_width(pb);
    img_h = gdk_pixbuf_get_height(pb);
    return TRUE;
}

static gboolean on_anim_frame(gpointer data) {
    (void)data;
    anim_timer = 0;
    if (!anim_iter) return G_SOURCE_REMOVE;
    if (gdk_pixbuf_animation_iter_advance(anim_iter, NULL)) {
        set_surface(gdk_pixbuf_animation_iter_get_pixbuf(anim_iter));
        view_invalidate();
    }
    int ms = gdk_pixbuf_animation_iter_get_delay_time(anim_iter);
    if (ms >= 0) anim_timer = g_timeout_add(MAX(ms, 20), on_anim_frame, NULL);
    return G_SOURCE_REMOVE;
}

static void image_load(const char *path) {
    GError *e = NULL;
    GdkPixbuf *pb = NULL;
    int w = 0, h = 0;
    image_free();
    if (gdk_pixbuf_get_file_info(path, &w, &h) && (w > MAX_SIDE || h > MAX_SIDE)) {
        /* cairo stops at 32767 pixels a side, and the RAM before that */
        pb = gdk_pixbuf_new_from_file_at_scale(path, MAX_SIDE, MAX_SIDE, TRUE, &e);
        img_scaled = pb != NULL;
    } else {
        anim = gdk_pixbuf_animation_new_from_file(path, &e);
        if (anim && gdk_pixbuf_animation_is_static_image(anim)) {
            pb = g_object_ref(gdk_pixbuf_animation_get_static_image(anim));
            g_clear_object(&anim);
        }
    }
    if (pb) {                   /* photos: turned as the camera was held */
        GdkPixbuf *up = gdk_pixbuf_apply_embedded_orientation(pb);
        if (up) { g_object_unref(pb); pb = up; }
    }
    if (anim) {
        anim_iter = gdk_pixbuf_animation_get_iter(anim, NULL);
        pb = g_object_ref(gdk_pixbuf_animation_iter_get_pixbuf(anim_iter));
    }
    if (pb && !set_surface(pb))
        load_err = g_strdup(_("Not enough memory for this image."));
    else if (!pb)
        load_err = g_strdup(e ? e->message : _("This file cannot be opened."));
    if (pb) g_object_unref(pb);
    g_clear_error(&e);
    if (!img) {                 /* no frames to play either */
        g_clear_object(&anim_iter);
        g_clear_object(&anim);
    } else if (anim_iter) {
        int ms = gdk_pixbuf_animation_iter_get_delay_time(anim_iter);
        if (ms >= 0) anim_timer = g_timeout_add(MAX(ms, 20), on_anim_frame, NULL);
    }
    if (dbg())
        g_printerr("lxtaz-image: %s %dx%d%s%s%s\n", path, img_w, img_h,
                   anim ? " animated" : "", img_scaled ? " scaled" : "",
                   load_err ? " FAILED" : "");
}

/* ---------- view: zoom and position ---------- */

static double fit_zoom(void) {
    int aw = gtk_widget_get_allocated_width(area);
    int ah = gtk_widget_get_allocated_height(area);
    if (!img || aw < 2 || ah < 2) return 1;
    double z = MIN((double)aw / img_w, (double)ah / img_h);
    return MIN(z, 1);
}

static double cur_zoom(void) {
    return fit ? fit_zoom() : zoom;
}

/* Top left of the image in the area at zoom z: centered when it fits,
 * else scrolled (the scroll is clamped here). */
static void view_origin(double z, double *x0, double *y0) {
    int aw = gtk_widget_get_allocated_width(area);
    int ah = gtk_widget_get_allocated_height(area);
    double dw = img_w * z, dh = img_h * z;
    if (dw <= aw) { scroll_x = 0; *x0 = floor((aw - dw) / 2); }
    else { scroll_x = CLAMP(scroll_x, 0, dw - aw); *x0 = -floor(scroll_x); }
    if (dh <= ah) { scroll_y = 0; *y0 = floor((ah - dh) / 2); }
    else { scroll_y = CLAMP(scroll_y, 0, dh - ah); *y0 = -floor(scroll_y); }
}

static gboolean overflows(void) {
    double z = cur_zoom();
    return img && (img_w * z > gtk_widget_get_allocated_width(area) ||
                   img_h * z > gtk_widget_get_allocated_height(area));
}

static gboolean on_title_idle(gpointer data) {
    (void)data;
    title_idle = 0;
    if (!win) return G_SOURCE_REMOVE;
    gboolean has = list && cur >= 0;
    gtk_widget_set_sensitive(btn_prev, has && list->len > 1);
    gtk_widget_set_sensitive(btn_next, has && list->len > 1);
    /* the actions follow the image, the changes and the selection */
    const struct { const char *name; gboolean on; } en[] = {
        { "rotate-left", img != NULL }, { "rotate-right", img != NULL },
        { "flip-h", img != NULL }, { "flip-v", img != NULL },
        { "save-as", img != NULL }, { "crop", sel_on },
        { "save", modified }, { "revert", modified },
    };
    for (guint i = 0; i < G_N_ELEMENTS(en); i++)
        g_simple_action_set_enabled(G_SIMPLE_ACTION(
            g_action_map_lookup_action(G_ACTION_MAP(win), en[i].name)), en[i].on);
    if (lbl_sel) {
        gchar *s = sel_on ? g_strdup_printf("%d × %d", sel_w, sel_h) : NULL;
        gtk_label_set_text(GTK_LABEL(lbl_sel), s ? s : "");
        g_free(s);
    }
    if (!has) {
        gtk_header_bar_set_title(GTK_HEADER_BAR(hbar), _("LXTaz Image"));
        gtk_header_bar_set_subtitle(GTK_HEADER_BAR(hbar), NULL);
        return G_SOURCE_REMOVE;
    }
    gchar *base = g_path_get_basename(g_ptr_array_index(list, cur));
    gchar *name = g_filename_display_name(base);
    gchar *sub;
    if (img)
        sub = g_strdup_printf("%d / %u  ·  %d × %d  ·  %d %%", cur + 1, list->len,
                              img_w, img_h, (int)round(cur_zoom() * 100));
    else
        sub = g_strdup_printf("%d / %u", cur + 1, list->len);
    gchar *title = g_strconcat(modified ? "*" : "", name, NULL);
    gtk_header_bar_set_title(GTK_HEADER_BAR(hbar), title);
    gtk_header_bar_set_subtitle(GTK_HEADER_BAR(hbar), sub);
    g_free(title);
    g_free(sub);
    g_free(name);
    g_free(base);
    return G_SOURCE_REMOVE;
}

/* From an idle: never change the header bar inside a size-allocate */
static void title_queue(void) {
    if (!title_idle) title_idle = g_idle_add(on_title_idle, NULL);
}

static void view_changed(void) {
    view_invalidate();
    title_queue();
}

/* Zoom keeping the image point under (px, py) of the area in place */
static void zoom_to(double z, double px, double py) {
    if (!img) return;
    double zo = cur_zoom(), x0, y0;
    z = CLAMP(z, MIN(ZOOM_MIN, zo), ZOOM_MAX);
    if (fabs(z - 1) < 0.01) z = 1;
    view_origin(zo, &x0, &y0);
    double ix = (px - x0) / zo, iy = (py - y0) / zo;
    fit = FALSE;
    zoom = z;
    scroll_x = ix * z - px;
    scroll_y = iy * z - py;
    if (dbg()) g_printerr("lxtaz-image: zoom %.3f\n", z);
    view_changed();
}

static void zoom_step(double factor) {
    zoom_to(cur_zoom() * factor, gtk_widget_get_allocated_width(area) / 2.0,
            gtk_widget_get_allocated_height(area) / 2.0);
}

static void zoom_fit(void) {
    fit = TRUE;
    scroll_x = scroll_y = 0;
    view_changed();
}

/* Scale the visible part of the image into the buffer. Fast filter
 * while things move, the good one (shrunk images) from the timer. */
static void view_render(gboolean good) {
    int aw = gtk_widget_get_allocated_width(area);
    int ah = gtk_widget_get_allocated_height(area);
    double z = cur_zoom(), x0, y0;
    view_origin(z, &x0, &y0);
    int dw = MAX(1, (int)round(img_w * z)), dh = MAX(1, (int)round(img_h * z));
    int vw = MAX(1, MIN(dw, aw)), vh = MAX(1, MIN(dh, ah));
    cairo_format_t fmt = cairo_image_surface_get_format(img);
    if (!view || cairo_image_surface_get_width(view) != vw ||
        cairo_image_surface_get_height(view) != vh ||
        cairo_image_surface_get_format(view) != fmt) {
        g_clear_pointer(&view, cairo_surface_destroy);
        view = cairo_image_surface_create(fmt, vw, vh);
    }
    view_x = MAX(x0, 0);
    view_y = MAX(y0, 0);
    cairo_t *cr = cairo_create(view);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_translate(cr, x0 - view_x, y0 - view_y);
    cairo_scale(cr, (double)dw / img_w, (double)dh / img_h);
    cairo_set_source_surface(cr, img, 0, 0);
    /* enlarged: real pixels */
    cairo_pattern_set_filter(cairo_get_source(cr),
        z >= 2 ? CAIRO_FILTER_NEAREST :
        z < 1 && good ? CAIRO_FILTER_GOOD : CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_destroy(cr);
    view_dirty = FALSE;
}

static gboolean on_refine_timer(gpointer data) {
    (void)data;
    refine_timer = 0;
    if (!img || anim_iter || view_dirty || cur_zoom() >= 1) return G_SOURCE_REMOVE;
    view_render(TRUE);
    gtk_widget_queue_draw(area);
    return G_SOURCE_REMOVE;
}

static void draw_message(GtkWidget *w, cairo_t *cr, const char *text) {
    int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
    PangoLayout *lay = gtk_widget_create_pango_layout(w, text);
    pango_layout_set_width(lay, MAX(aw - 48, 100) * PANGO_SCALE);
    pango_layout_set_alignment(lay, PANGO_ALIGN_CENTER);
    int tw, th;
    pango_layout_get_pixel_size(lay, &tw, &th);
    if (is_fullscreen) {
        cairo_set_source_rgb(cr, 0.8, 0.8, 0.8);
        cairo_move_to(cr, 24, (ah - th) / 2);
        pango_cairo_show_layout(cr, lay);
    } else {
        gtk_render_layout(gtk_widget_get_style_context(w), cr, 24, (ah - th) / 2, lay);
    }
    g_object_unref(lay);
}

static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    (void)data;
    int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
    if (is_fullscreen) {
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_paint(cr);
    } else {
        gtk_render_background(gtk_widget_get_style_context(w), cr, 0, 0, aw, ah);
    }
    if (!img) {
        draw_message(w, cr, load_err ? load_err :
                     _("Open an image or drop one here"));
        return FALSE;
    }
    if (view_dirty) {
        view_render(FALSE);
        if (refine_timer) g_source_remove(refine_timer);
        refine_timer = 0;
        if (cur_zoom() < 1 && !anim_iter)
            refine_timer = g_timeout_add(REFINE_MS, on_refine_timer, NULL);
    }
    cairo_set_source_surface(cr, view, view_x, view_y);
    cairo_paint(cr);
    if (sel_on) draw_selection(cr);
    return FALSE;
}

static void on_area_size(GtkWidget *w, GdkRectangle *a, gpointer data) {
    (void)w; (void)a; (void)data;
    view_dirty = TRUE;                  /* a draw follows */
    if (fit) title_queue();
}

/* ---------- navigation, slideshow, fullscreen ---------- */

static gboolean on_slide_timer(gpointer data);

static void slide_arm(void) {
    if (slide_timer) g_source_remove(slide_timer);
    slide_timer = g_timeout_add_seconds(slide_secs, on_slide_timer, NULL);
}

static void show_index(int i) {
    if (!list || !list->len) return;
    cur = CLAMP(i, 0, (int)list->len - 1);
    GdkWindow *gw = gtk_widget_get_window(win);
    if (gw && !is_fullscreen) {         /* big photos take a moment */
        GdkCursor *c = gdk_cursor_new_from_name(gdk_window_get_display(gw), "wait");
        gdk_window_set_cursor(gw, c);
        if (c) g_object_unref(c);
        gdk_display_flush(gdk_window_get_display(gw));
    }
    image_load(g_ptr_array_index(list, cur));
    if (gw && !is_fullscreen) gdk_window_set_cursor(gw, NULL);
    fit = TRUE;
    scroll_x = scroll_y = 0;
    view_changed();
    if (slide_timer) slide_arm();       /* the delay starts once shown */
}

/* Next or previous image, around the ends */
static void go(int step) {
    if (!list || list->len < 2 || !leave_ok()) return;
    show_index((cur + step + (int)list->len) % (int)list->len);
}

static gboolean on_slide_timer(gpointer data) {
    (void)data;
    slide_timer = 0;
    slide_arm();
    go(1);
    return G_SOURCE_REMOVE;
}

static void slideshow_set(gboolean on) {
    if (on == (slide_timer != 0)) return;
    if (on) {
        if (!list || list->len < 2) return;
        slide_full = !is_fullscreen;
        if (slide_full) gtk_window_fullscreen(GTK_WINDOW(win));
        slide_arm();
    } else {
        g_source_remove(slide_timer);
        slide_timer = 0;
        if (slide_full && is_fullscreen) gtk_window_unfullscreen(GTK_WINDOW(win));
        slide_full = FALSE;
    }
    if (dbg()) g_printerr("lxtaz-image: slideshow %d (%d s)\n", on, slide_secs);
    GAction *a = g_action_map_lookup_action(G_ACTION_MAP(win), "slideshow");
    g_simple_action_set_state(G_SIMPLE_ACTION(a), g_variant_new_boolean(on));
}

static void toggle_fullscreen(void) {
    if (is_fullscreen) gtk_window_unfullscreen(GTK_WINDOW(win));
    else gtk_window_fullscreen(GTK_WINDOW(win));
}

/* Area cursor: hidden (idle fullscreen), a cross in edit mode, else default */
static void area_cursor(void) {
    GdkWindow *gw = gtk_widget_get_window(area);
    if (!gw) return;
    GdkDisplay *dpy = gdk_window_get_display(gw);
    GdkCursor *c = cursor_hidden ? gdk_cursor_new_for_display(dpy, GDK_BLANK_CURSOR) :
                   editing ? gdk_cursor_new_from_name(dpy, "crosshair") : NULL;
    gdk_window_set_cursor(gw, c);
    if (c) g_object_unref(c);
}

static void set_cursor_hidden(gboolean hidden) {
    cursor_hidden = hidden;
    area_cursor();
}

static gboolean on_hide_timer(gpointer data) {
    (void)data;
    hide_timer = 0;
    if (is_fullscreen && !editing) set_cursor_hidden(TRUE);
    return G_SOURCE_REMOVE;
}

static void poke_cursor(void) {
    if (!is_fullscreen) return;
    set_cursor_hidden(FALSE);
    if (hide_timer) g_source_remove(hide_timer);
    hide_timer = g_timeout_add(HIDE_MS, on_hide_timer, NULL);
}

static gboolean on_window_state(GtkWidget *w, GdkEventWindowState *e, gpointer data) {
    (void)w; (void)data;
    if (!(e->changed_mask & GDK_WINDOW_STATE_FULLSCREEN)) return FALSE;
    is_fullscreen = (e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
    if (dbg()) g_printerr("lxtaz-image: fullscreen %d\n", is_fullscreen);
    if (toolbar) gtk_widget_set_visible(toolbar, editing && !is_fullscreen);
    if (is_fullscreen) {
        poke_cursor();
    } else {
        if (hide_timer) g_source_remove(hide_timer);
        hide_timer = 0;
        set_cursor_hidden(FALSE);
        slide_full = FALSE;             /* left by hand: stop there */
        slideshow_set(FALSE);
    }
    gtk_widget_queue_draw(area);
    return FALSE;
}

static void trash_current(void) {
    if (!list || cur < 0) return;
    GFile *f = g_file_new_for_path(g_ptr_array_index(list, cur));
    GError *e = NULL;
    if (!g_file_trash(f, NULL, &e)) {
        GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
            GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s",
            _("This image cannot be moved to the trash."));
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", e->message);
        gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
        g_clear_error(&e);
        g_object_unref(f);
        return;
    }
    g_object_unref(f);
    g_ptr_array_remove_index(list, cur);
    if (list->len) {
        show_index(cur);                /* the next one, or the new last */
    } else {
        cur = -1;
        image_free();
        slideshow_set(FALSE);
        view_changed();
    }
}

/* ---------- editing: rotate, flip, crop, save ---------- */

static void error_dialog(const char *what, const char *why) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", what);
    if (why) gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", why);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

/* The pixels changed: in place (s NULL) or into a new surface */
static void edited(cairo_surface_t *s) {
    if (s) {
        cairo_surface_destroy(img);
        img = s;
        img_w = cairo_image_surface_get_width(s);
        img_h = cairo_image_surface_get_height(s);
    }
    cairo_surface_mark_dirty(img);
    if (anim_timer) g_source_remove(anim_timer);    /* an animation: this frame */
    anim_timer = 0;
    g_clear_object(&anim_iter);
    g_clear_object(&anim);
    modified = TRUE;
    sel_on = sel_drag = FALSE;
    slideshow_set(FALSE);
    if (dbg()) g_printerr("lxtaz-image: edited, now %dx%d\n", img_w, img_h);
    view_changed();
}

/* Empty surface for an edit, NULL (and a message) without memory */
static cairo_surface_t *new_surface(int w, int h) {
    cairo_surface_t *s = cairo_image_surface_create(
        cairo_image_surface_get_format(img), w, h);
    if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) return s;
    cairo_surface_destroy(s);
    error_dialog(_("Not enough memory for this image."), NULL);
    return NULL;
}

/* Quarter turn, pixel for pixel (both formats are 4 bytes a pixel) */
static void rotate(gboolean clockwise) {
    if (!img) return;
    cairo_surface_t *s = new_surface(img_h, img_w);
    if (!s) return;
    cairo_surface_flush(img);
    const guchar *src = cairo_image_surface_get_data(img);
    guchar *dst = cairo_image_surface_get_data(s);
    int ss = cairo_image_surface_get_stride(img), ds = cairo_image_surface_get_stride(s);
    for (int ny = 0; ny < img_w; ny++) {
        guint32 *q = (guint32 *)(dst + (gsize)ny * ds);
        int x = clockwise ? ny : img_w - 1 - ny;
        for (int nx = 0; nx < img_h; nx++) {
            int y = clockwise ? img_h - 1 - nx : nx;
            q[nx] = ((const guint32 *)(src + (gsize)y * ss))[x];
        }
    }
    edited(s);
}

static void flip(gboolean horizontal) {
    if (!img) return;
    cairo_surface_flush(img);
    guchar *d = cairo_image_surface_get_data(img);
    int st = cairo_image_surface_get_stride(img);
    if (horizontal) {
        for (int y = 0; y < img_h; y++) {
            guint32 *p = (guint32 *)(d + (gsize)y * st);
            for (int x = 0; x < img_w / 2; x++) {
                guint32 t = p[x];
                p[x] = p[img_w - 1 - x];
                p[img_w - 1 - x] = t;
            }
        }
    } else {
        guchar *t = g_malloc(st);
        for (int y = 0; y < img_h / 2; y++) {
            guchar *a = d + (gsize)y * st, *b = d + (gsize)(img_h - 1 - y) * st;
            memcpy(t, a, st);
            memcpy(a, b, st);
            memcpy(b, t, st);
        }
        g_free(t);
    }
    edited(NULL);
}

/* Keep the selection only */
static void crop(void) {
    if (!img || !sel_on) return;
    cairo_surface_t *s = new_surface(sel_w, sel_h);
    if (!s) return;
    cairo_surface_flush(img);
    const guchar *src = cairo_image_surface_get_data(img);
    guchar *dst = cairo_image_surface_get_data(s);
    int ss = cairo_image_surface_get_stride(img), ds = cairo_image_surface_get_stride(s);
    for (int y = 0; y < sel_h; y++)
        memcpy(dst + (gsize)y * ds, src + (gsize)(sel_y + y) * ss + sel_x * 4, sel_w * 4);
    fit = TRUE;
    scroll_x = scroll_y = 0;
    edited(s);
}

/* gdk-pixbuf writer for a file name, from its extension ("png", "jpeg"...),
 * NULL when nothing installed writes it. */
static gchar *writer_for(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot || strchr(dot, '/')) return NULL;
    gchar *low = g_ascii_strdown(dot + 1, -1), *name = NULL;
    GSList *fmts = gdk_pixbuf_get_formats();
    for (GSList *l = fmts; l && !name; l = l->next) {
        if (!gdk_pixbuf_format_is_writable(l->data)) continue;
        gchar **e = gdk_pixbuf_format_get_extensions(l->data);
        for (int i = 0; e[i] && !name; i++)
            if (!strcmp(e[i], low)) name = gdk_pixbuf_format_get_name(l->data);
        g_strfreev(e);
    }
    g_slist_free(fmts);
    g_free(low);
    return name;
}

/* The image as a pixbuf to write. Without `alpha` (JPEG, BMP) the
 * transparent parts are laid on white. */
static GdkPixbuf *pixbuf_from_surface(gboolean alpha) {
    gboolean has_a = cairo_image_surface_get_format(img) == CAIRO_FORMAT_ARGB32;
    GdkPixbuf *pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, has_a && alpha, 8, img_w, img_h);
    if (!pb) return NULL;
    cairo_surface_flush(img);
    const guchar *src = cairo_image_surface_get_data(img);
    guchar *dst = gdk_pixbuf_get_pixels(pb);
    int ss = cairo_image_surface_get_stride(img), ds = gdk_pixbuf_get_rowstride(pb);
    for (int y = 0; y < img_h; y++) {
        const guint32 *q = (const guint32 *)(src + (gsize)y * ss);
        guchar *p = dst + (gsize)y * ds;
        for (int x = 0; x < img_w; x++) {
            guint a = q[x] >> 24, r = q[x] >> 16 & 255, g = q[x] >> 8 & 255, b = q[x] & 255;
            if (!has_a) {
                *p++ = r; *p++ = g; *p++ = b;
            } else if (alpha) {     /* back from colors times alpha */
                *p++ = a ? MIN(255, (r * 255 + a / 2) / a) : 0;
                *p++ = a ? MIN(255, (g * 255 + a / 2) / a) : 0;
                *p++ = a ? MIN(255, (b * 255 + a / 2) / a) : 0;
                *p++ = a;
            } else {
                *p++ = r + 255 - a; *p++ = g + 255 - a; *p++ = b + 255 - a;
            }
        }
    }
    return pb;
}

/* Write the image, the type from the name; encoded in memory first so a
 * failure never leaves half a file. */
static gboolean save_to(const char *path) {
    gchar *type = writer_for(path);
    if (!type) {
        error_dialog(_("This file type cannot be written."),
                     _("Use a name ending in .png or .jpg."));
        return FALSE;
    }
    gboolean jpeg = !strcmp(type, "jpeg");
    GdkPixbuf *pb = pixbuf_from_surface(!jpeg && strcmp(type, "bmp"));
    gchar *buf = NULL;
    gsize len = 0;
    GError *e = NULL;
    gboolean ok = FALSE;
    if (!pb)
        g_set_error_literal(&e, G_FILE_ERROR, G_FILE_ERROR_NOMEM,
                            _("Not enough memory for this image."));
    else if (jpeg)
        ok = gdk_pixbuf_save_to_buffer(pb, &buf, &len, type, &e, "quality", "90", NULL);
    else
        ok = gdk_pixbuf_save_to_buffer(pb, &buf, &len, type, &e, NULL);
    g_clear_object(&pb);
    if (ok) ok = g_file_set_contents(path, buf, len, &e);
    g_free(buf);
    if (dbg()) g_printerr("lxtaz-image: save %s as %s: %s\n", path, type, ok ? "ok" : "FAILED");
    g_free(type);
    if (!ok) {
        error_dialog(_("The image cannot be saved."), e ? e->message : NULL);
        g_clear_error(&e);
        return FALSE;
    }
    modified = FALSE;
    img_scaled = FALSE;
    /* a new name: it joins the list, right after the original */
    int at = -1;
    for (guint i = 0; i < list->len && at < 0; i++)
        if (!strcmp(g_ptr_array_index(list, i), path)) at = i;
    if (at < 0) g_ptr_array_insert(list, at = cur + 1, g_strdup(path));
    cur = at;
    title_queue();
    return TRUE;
}

static gboolean save_as(void) {
    if (!img) return FALSE;
    GtkFileChooserNative *dlg = gtk_file_chooser_native_new(
        _("Save the image as"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_SAVE,
        _("_Save"), _("_Cancel"));
    GtkFileChooser *fc = GTK_FILE_CHOOSER(dlg);
    gtk_file_chooser_set_do_overwrite_confirmation(fc, TRUE);
    const char *path = g_ptr_array_index(list, cur);
    gchar *dir = g_path_get_dirname(path), *base = g_path_get_basename(path);
    gchar *type = writer_for(path);
    if (!type) {                /* a type we only read: offer PNG */
        char *dot = strrchr(base, '.');
        if (dot) *dot = 0;
        gchar *png = g_strconcat(base, ".png", NULL);
        g_free(base);
        base = png;
    }
    gtk_file_chooser_set_current_folder(fc, dir);
    gtk_file_chooser_set_current_name(fc, base);
    g_free(type);
    g_free(base);
    g_free(dir);
    gboolean ok = FALSE;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        gchar *to = gtk_file_chooser_get_filename(fc);
        ok = to && save_to(to);
        g_free(to);
    }
    g_object_unref(dlg);
    return ok;
}

/* Over the file itself when its type can be written, else Save As */
static gboolean save(void) {
    if (!img) return FALSE;
    const char *path = g_ptr_array_index(list, cur);
    gchar *type = writer_for(path);
    gboolean direct = type && !img_scaled;
    g_free(type);
    return direct ? save_to(path) : save_as();
}

/* Before the image goes away: TRUE when it may (saved, or changes dropped) */
static gboolean leave_ok(void) {
    if (!modified || !img) return TRUE;
    gchar *base = g_path_get_basename(g_ptr_array_index(list, cur));
    gchar *name = g_filename_display_name(base);
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, _("Save the changes to “%s”?"), name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s",
        _("They are lost if you do not save them."));
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Discard"), GTK_RESPONSE_REJECT,
        _("_Cancel"), GTK_RESPONSE_CANCEL, _("_Save"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    int r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    g_free(name);
    g_free(base);
    if (r == GTK_RESPONSE_ACCEPT) return save();
    if (r != GTK_RESPONSE_REJECT) return FALSE;
    modified = FALSE;
    return TRUE;
}

static void revert(void) {
    if (modified) show_index(cur);
}


static GtkWidget *tool_button(const char *icon, const char *label, const char *tip,
                              const char *action) {
    GtkWidget *b = icon ? gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON)
                        : gtk_button_new_with_label(label);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(b, tip);
    gtk_widget_set_can_focus(b, FALSE);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    return b;
}

/* The edit bar, built the first time the edit mode is used */
static void build_toolbar(void) {
    toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(toolbar), "editbar");
    GtkBox *b = GTK_BOX(toolbar);
    gtk_box_pack_start(b, tool_button("object-rotate-left-symbolic", NULL,
        _("Rotate left (Shift+R)"), "win.rotate-left"), FALSE, FALSE, 0);
    gtk_box_pack_start(b, tool_button("object-rotate-right-symbolic", NULL,
        _("Rotate right (R)"), "win.rotate-right"), FALSE, FALSE, 0);
    gtk_box_pack_start(b, tool_button("object-flip-horizontal-symbolic", NULL,
        _("Flip horizontally (H)"), "win.flip-h"), FALSE, FALSE, 0);
    gtk_box_pack_start(b, tool_button("object-flip-vertical-symbolic", NULL,
        _("Flip vertically (V)"), "win.flip-v"), FALSE, FALSE, 0);
    gtk_box_pack_start(b, gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 4);
    gtk_box_pack_start(b, tool_button(NULL, _("Crop"),
        _("Keep the selection only (Enter)"), "win.crop"), FALSE, FALSE, 0);
    lbl_sel = gtk_label_new(NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl_sel), "dim-label");
    gtk_box_pack_start(b, lbl_sel, FALSE, FALSE, 6);
    gtk_box_pack_end(b, tool_button("document-save-symbolic", NULL,
        _("Save (Ctrl+S)"), "win.save"), FALSE, FALSE, 0);
    gtk_box_pack_end(b, tool_button("document-revert-symbolic", NULL,
        _("Revert to the file"), "win.revert"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), toolbar, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(vbox), toolbar, 0);
    gtk_widget_show_all(toolbar);
}

/* Edit mode: the edit bar, and the left button draws a selection */
static void edit_set(gboolean on) {
    editing = on;
    if (!on) sel_on = sel_drag = FALSE;
    if (on && !toolbar) build_toolbar();
    if (toolbar) gtk_widget_set_visible(toolbar, on && !is_fullscreen);
    area_cursor();
    g_simple_action_set_state(G_SIMPLE_ACTION(
        g_action_map_lookup_action(G_ACTION_MAP(win), "edit")),
        g_variant_new_boolean(on));
    gtk_widget_queue_draw(area);
    title_queue();
}

/* Area point to image pixel, kept inside the image */
static void to_image(double px, double py, int *ix, int *iy) {
    double z = cur_zoom(), x0, y0;
    view_origin(z, &x0, &y0);
    *ix = CLAMP((int)round((px - x0) / z), 0, img_w);
    *iy = CLAMP((int)round((py - y0) / z), 0, img_h);
}

/* The selection over the image: the rest dimmed, a two color frame */
static void draw_selection(cairo_t *cr) {
    double z = cur_zoom(), x0, y0;
    view_origin(z, &x0, &y0);
    double x = round(x0 + sel_x * z), y = round(y0 + sel_y * z);
    double w = MAX(1, round(sel_w * z)), h = MAX(1, round(sel_h * z));
    cairo_save(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, x0, y0, round(img_w * z), round(img_h * z));
    cairo_rectangle(cr, x, y, w, h);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.5);
    cairo_fill(cr);
    const double dash[] = { 4, 4 };
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_stroke_preserve(cr);
    cairo_set_dash(cr, dash, 2, 0);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_stroke(cr);
    cairo_restore(cr);
}

/* ---------- mouse, keys, drop ---------- */

static void popup_menu(GdkEvent *ev) {
    GtkWidget *m = gtk_menu_new_from_model(menu_model);
    gtk_menu_attach_to_widget(GTK_MENU(m), win, NULL);
    g_signal_connect(m, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(m), ev);
}

static gboolean on_button(GtkWidget *w, GdkEventButton *e, gpointer data) {
    (void)w; (void)data;
    if (e->type == GDK_2BUTTON_PRESS && e->button == 1 && !editing) {
        dragging = FALSE;
        toggle_fullscreen();
    } else if (e->type == GDK_BUTTON_PRESS) {
        if (e->button == 1 && editing) {        /* a new selection */
            if (!img) return TRUE;
            sel_drag = TRUE;
            sel_on = FALSE;
            to_image(e->x, e->y, &sel_ax, &sel_ay);
            gtk_widget_queue_draw(area);
            title_queue();
        } else if ((e->button == 1 || e->button == 2) && overflows()) {
            dragging = TRUE;
            drag_x = e->x_root; drag_y = e->y_root;
            drag_sx = scroll_x; drag_sy = scroll_y;
        } else if (e->button == 3) {
            popup_menu((GdkEvent *)e);
        } else if (e->button == 8) {    /* mouse back / forward */
            go(-1);
        } else if (e->button == 9) {
            go(1);
        }
    } else if (e->type == GDK_BUTTON_RELEASE && (e->button == 1 || e->button == 2)) {
        dragging = FALSE;
        if (e->button == 1) sel_drag = FALSE;
    }
    return TRUE;
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *e, gpointer data) {
    (void)w; (void)data;
    poke_cursor();
    if (sel_drag && (e->state & GDK_BUTTON1_MASK)) {
        int ix, iy;
        to_image(e->x, e->y, &ix, &iy);
        sel_x = MIN(ix, sel_ax);
        sel_y = MIN(iy, sel_ay);
        sel_w = abs(ix - sel_ax);
        sel_h = abs(iy - sel_ay);
        sel_on = sel_w > 0 && sel_h > 0;
        gtk_widget_queue_draw(area);    /* drawn over the view, no rescale */
        title_queue();
    } else if (dragging && (e->state & (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK))) {
        scroll_x = drag_sx - (e->x_root - drag_x);
        scroll_y = drag_sy - (e->y_root - drag_y);
        view_invalidate();
    }
    return FALSE;
}

static gboolean on_scroll(GtkWidget *w, GdkEventScroll *e, gpointer data) {
    (void)w; (void)data;
    int steps = 0;
    if (e->direction == GDK_SCROLL_UP) steps = 1;
    else if (e->direction == GDK_SCROLL_DOWN) steps = -1;
    else if (e->direction == GDK_SCROLL_SMOOTH) {
        wheel_acc -= e->delta_y;
        steps = (int)wheel_acc;
        wheel_acc -= steps;
    }
    if (!steps) return TRUE;
    if (e->state & GDK_CONTROL_MASK) go(steps > 0 ? -1 : 1);   /* up: previous */
    else zoom_to(cur_zoom() * pow(ZOOM_STEP, steps), e->x, e->y);
    return TRUE;
}

/* Arrows: move a zoomed image, else change image */
static void arrow(int dx, int dy) {
    if (!overflows()) {
        if (dx) go(dx);
        return;
    }
    scroll_x += dx * gtk_widget_get_allocated_width(area) / 8.0;
    scroll_y += dy * gtk_widget_get_allocated_height(area) / 8.0;
    view_invalidate();
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer data) {
    (void)w; (void)data;
    guint mods = e->state & gtk_accelerator_get_default_mod_mask();
    if (mods == GDK_CONTROL_MASK) {
        if (e->keyval == GDK_KEY_q || e->keyval == GDK_KEY_w) {
            gtk_window_close(GTK_WINDOW(win));
            return TRUE;
        }
        return FALSE;
    }
    if (mods & ~GDK_SHIFT_MASK) return FALSE;
    switch (e->keyval) {
    case GDK_KEY_Right: case GDK_KEY_KP_Right: arrow(1, 0); break;
    case GDK_KEY_Left: case GDK_KEY_KP_Left: arrow(-1, 0); break;
    case GDK_KEY_Up: case GDK_KEY_KP_Up: arrow(0, -1); break;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: arrow(0, 1); break;
    case GDK_KEY_space: case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down:
    case GDK_KEY_n: go(1); break;
    case GDK_KEY_BackSpace: case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up:
    case GDK_KEY_p: go(-1); break;
    case GDK_KEY_Home: case GDK_KEY_KP_Home:
        if (leave_ok()) show_index(0);
        break;
    case GDK_KEY_End: case GDK_KEY_KP_End:
        if (list && leave_ok()) show_index(list->len - 1);
        break;
    case GDK_KEY_e: edit_set(!editing); break;
    case GDK_KEY_r: rotate(TRUE); break;
    case GDK_KEY_R: rotate(FALSE); break;
    case GDK_KEY_h: flip(TRUE); break;
    case GDK_KEY_v: flip(FALSE); break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter:
        if (!sel_on) return FALSE;
        crop();
        break;
    case GDK_KEY_plus: case GDK_KEY_equal: case GDK_KEY_KP_Add:
        zoom_step(ZOOM_STEP); break;
    case GDK_KEY_minus: case GDK_KEY_KP_Subtract: zoom_step(1 / ZOOM_STEP); break;
    case GDK_KEY_0: case GDK_KEY_KP_0: zoom_fit(); break;
    case GDK_KEY_1: case GDK_KEY_KP_1: zoom_step(1 / cur_zoom()); break;
    case GDK_KEY_f: toggle_fullscreen(); break;
    case GDK_KEY_s: slideshow_set(!slide_timer); break;
    case GDK_KEY_Delete: case GDK_KEY_KP_Delete: trash_current(); break;
    case GDK_KEY_Escape:
        if (sel_on || sel_drag) {
            sel_on = sel_drag = FALSE;
            gtk_widget_queue_draw(area);
            title_queue();
        } else if (slide_timer && !slide_full) slideshow_set(FALSE);
        else if (is_fullscreen) gtk_window_unfullscreen(GTK_WINDOW(win));
        break;
    case GDK_KEY_q: gtk_window_close(GTK_WINDOW(win)); break;
    default: return FALSE;
    }
    return TRUE;
}

static void open_dialog(void) {
    GtkFileChooserNative *dlg = gtk_file_chooser_native_new(
        _("Open images"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN,
        _("_Open"), _("_Cancel"));
    GtkFileChooser *fc = GTK_FILE_CHOOSER(dlg);
    gtk_file_chooser_set_select_multiple(fc, TRUE);
    GtkFileFilter *images = gtk_file_filter_new();
    gtk_file_filter_set_name(images, _("Images"));
    gtk_file_filter_add_pixbuf_formats(images);
    gtk_file_chooser_add_filter(fc, images);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, _("All files"));
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(fc, all);
    if (list && cur >= 0) {
        gchar *dir = g_path_get_dirname(g_ptr_array_index(list, cur));
        gtk_file_chooser_set_current_folder(fc, dir);
        g_free(dir);
    }
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        GSList *files = gtk_file_chooser_get_filenames(fc);
        GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
        for (GSList *l = files; l; l = l->next) g_ptr_array_add(paths, l->data);
        g_slist_free(files);
        open_paths(paths);
    }
    g_object_unref(dlg);
}

static void on_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y,
                    GtkSelectionData *sel, guint info, guint time, gpointer data) {
    (void)w; (void)x; (void)y; (void)info; (void)data;
    gchar **uris = gtk_selection_data_get_uris(sel);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    for (int i = 0; uris && uris[i]; i++) {
        gchar *p = g_filename_from_uri(uris[i], NULL, NULL);
        if (p) g_ptr_array_add(paths, p);
    }
    g_strfreev(uris);
    gtk_drag_finish(ctx, paths->len > 0, FALSE, time);
    if (paths->len) open_paths(paths);
    else g_ptr_array_unref(paths);
}

/* ---------- settings (slideshow delay) ---------- */

static gchar *conf_path(void) {
    return g_build_filename(g_get_user_config_dir(), "lxtaz", "image.conf", NULL);
}

static void load_settings(void) {
    GKeyFile *kf = g_key_file_new();
    gchar *p = conf_path();
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
        int s = g_key_file_get_integer(kf, "image", "slideshow", NULL);
        if (s > 0) slide_secs = CLAMP(s, 1, 3600);
    }
    g_free(p);
    g_key_file_free(kf);
}

static void save_settings(void) {
    GKeyFile *kf = g_key_file_new();
    gchar *p = conf_path();
    g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_integer(kf, "image", "slideshow", slide_secs);
    gchar *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0755);
    g_key_file_save_to_file(kf, p, NULL);
    g_free(dir);
    g_free(p);
    g_key_file_free(kf);
}

/* ---------- menu, about, keyboard shortcuts ---------- */

#define ACTION(name, code) \
    static void name(GSimpleAction *a, GVariant *p, gpointer d) { \
        (void)a; (void)p; (void)d; code; }

ACTION(a_open, open_dialog())
ACTION(a_prev, go(-1))
ACTION(a_next, go(1))
ACTION(a_zoom_in, zoom_step(ZOOM_STEP))
ACTION(a_zoom_out, zoom_step(1 / ZOOM_STEP))
ACTION(a_zoom_fit, zoom_fit())
ACTION(a_zoom_one, zoom_step(1 / cur_zoom()))
ACTION(a_fullscreen, toggle_fullscreen())
ACTION(a_trash, trash_current())
ACTION(a_rotate_left, rotate(FALSE))
ACTION(a_rotate_right, rotate(TRUE))
ACTION(a_flip_h, flip(TRUE))
ACTION(a_flip_v, flip(FALSE))
ACTION(a_crop, crop())
ACTION(a_save, save())
ACTION(a_save_as, save_as())
ACTION(a_revert, revert())

static void a_edit(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a; (void)d;
    edit_set(g_variant_get_boolean(v));
}

static void a_slideshow(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a; (void)d;
    slideshow_set(g_variant_get_boolean(v));
}

static void a_delay(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)d;
    int s = atoi(g_variant_get_string(v, NULL));
    if (s < 1) return;
    slide_secs = s;
    g_simple_action_set_state(a, v);
    save_settings();
    if (slide_timer) slide_arm();
}

static void a_about(GSimpleAction *a, GVariant *p, gpointer d) {
    (void)a; (void)p; (void)d;
    const char *authors[] = { "Christophe Lincoln <pankso@slitaz.org>", NULL };
    gtk_show_about_dialog(GTK_WINDOW(win),
        "program-name", _("LXTaz Image"), "version", VERSION,
        "logo-icon-name", "lxtaz-image",
        "comments", _("Light image viewer and editor for SliTaz"),
        "website", "https://slitaz.org", "license-type", GTK_LICENSE_BSD,
        "authors", authors, NULL);
}

/* GTK's shortcuts window, built here (no .ui file) */
static void a_shortcuts(GSimpleAction *a, GVariant *p, gpointer d) {
    (void)a; (void)p; (void)d;
    static const struct { const char *accel, *title; } keys[] = {
        { NULL, N_("Images") },
        { "Right space Page_Down", N_("Next image") },
        { "Left BackSpace Page_Up", N_("Previous image") },
        { "Home", N_("First image") },
        { "End", N_("Last image") },
        { "Delete", N_("Move to the trash") },
        { "<Primary>o", N_("Open images") },
        { NULL, N_("Zoom") },
        { "plus", N_("Zoom in") },
        { "minus", N_("Zoom out") },
        { "0", N_("Best fit") },
        { "1", N_("Normal size") },
        { "Left Right Up Down", N_("Move a zoomed image") },
        { NULL, N_("Edit") },
        { "e", N_("Edit mode: drag to select") },
        { "r", N_("Rotate right") },
        { "<Shift>r", N_("Rotate left") },
        { "h", N_("Flip horizontally") },
        { "v", N_("Flip vertically") },
        { "Return", N_("Crop to the selection") },
        { "<Primary>s", N_("Save") },
        { "<Primary><Shift>s", N_("Save as") },
        { NULL, N_("Window") },
        { "f F11", N_("Fullscreen") },
        { "s F5", N_("Slideshow") },
        { "Escape", N_("Leave the fullscreen or the slideshow") },
        { "F1", N_("Keyboard shortcuts") },
        { "q <Primary>q", N_("Quit") },
    };
    GtkWidget *sw = g_object_new(GTK_TYPE_SHORTCUTS_WINDOW, "modal", TRUE,
                                 "transient-for", win, NULL);
    GtkWidget *sec = g_object_new(GTK_TYPE_SHORTCUTS_SECTION,
                                  "section-name", "main", "visible", TRUE, NULL);
    GtkWidget *grp = NULL;
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        if (!keys[i].accel) {
            grp = g_object_new(GTK_TYPE_SHORTCUTS_GROUP, "title", _(keys[i].title),
                               "visible", TRUE, NULL);
            gtk_container_add(GTK_CONTAINER(sec), grp);
            continue;
        }
        gtk_container_add(GTK_CONTAINER(grp), g_object_new(GTK_TYPE_SHORTCUTS_SHORTCUT,
            "accelerator", keys[i].accel, "title", _(keys[i].title),
            "visible", TRUE, NULL));
    }
    gtk_container_add(GTK_CONTAINER(sw), sec);
    gtk_widget_show(sw);
}

static const GActionEntry win_actions[] = {
    { "open", a_open, NULL, NULL, NULL, { 0 } },
    { "prev", a_prev, NULL, NULL, NULL, { 0 } },
    { "next", a_next, NULL, NULL, NULL, { 0 } },
    { "zoom-in", a_zoom_in, NULL, NULL, NULL, { 0 } },
    { "zoom-out", a_zoom_out, NULL, NULL, NULL, { 0 } },
    { "zoom-fit", a_zoom_fit, NULL, NULL, NULL, { 0 } },
    { "zoom-one", a_zoom_one, NULL, NULL, NULL, { 0 } },
    { "fullscreen", a_fullscreen, NULL, NULL, NULL, { 0 } },
    { "slideshow", NULL, NULL, "false", a_slideshow, { 0 } },
    { "delay", NULL, "s", "'5'", a_delay, { 0 } },
    { "trash", a_trash, NULL, NULL, NULL, { 0 } },
    { "edit", NULL, NULL, "false", a_edit, { 0 } },
    { "rotate-left", a_rotate_left, NULL, NULL, NULL, { 0 } },
    { "rotate-right", a_rotate_right, NULL, NULL, NULL, { 0 } },
    { "flip-h", a_flip_h, NULL, NULL, NULL, { 0 } },
    { "flip-v", a_flip_v, NULL, NULL, NULL, { 0 } },
    { "crop", a_crop, NULL, NULL, NULL, { 0 } },
    { "save", a_save, NULL, NULL, NULL, { 0 } },
    { "save-as", a_save_as, NULL, NULL, NULL, { 0 } },
    { "revert", a_revert, NULL, NULL, NULL, { 0 } },
    { "shortcuts", a_shortcuts, NULL, NULL, NULL, { 0 } },
    { "about", a_about, NULL, NULL, NULL, { 0 } },
};

/* One menu for the header bar button and the right click */
static GMenuModel *build_menu(void) {
    static const struct { const char *label, *action; } items[] = {
        { N_("_Open…"), "win.open" },
        { NULL, NULL },
        { N_("_Previous Image"), "win.prev" },
        { N_("_Next Image"), "win.next" },
        { NULL, NULL },
        { N_("Zoom _In"), "win.zoom-in" },
        { N_("Zoom O_ut"), "win.zoom-out" },
        { N_("_Best Fit"), "win.zoom-fit" },
        { N_("Normal Si_ze"), "win.zoom-one" },
        { NULL, NULL },
        { N_("_Fullscreen"), "win.fullscreen" },
        { N_("_Slideshow"), "win.slideshow" },
        { NULL, "delay" },
        { NULL, NULL },
        { N_("_Edit Mode"), "win.edit" },
        { N_("Sa_ve"), "win.save" },
        { N_("Save _As…"), "win.save-as" },
        { N_("_Revert"), "win.revert" },
        { NULL, NULL },
        { N_("Move to the _Trash"), "win.trash" },
        { NULL, NULL },
        { N_("_Keyboard Shortcuts"), "win.shortcuts" },
        { N_("_About LXTaz Image"), "win.about" },
    };
    static const int delays[] = { 3, 5, 10, 30 };
    GMenu *m = g_menu_new(), *s = g_menu_new();
    for (guint i = 0; i < G_N_ELEMENTS(items); i++) {
        if (items[i].label) {
            g_menu_append(s, _(items[i].label), items[i].action);
        } else if (items[i].action) {   /* the delay submenu */
            GMenu *sub = g_menu_new();
            for (guint k = 0; k < G_N_ELEMENTS(delays); k++) {
                gchar *l = g_strdup_printf(ngettext("%d second", "%d seconds",
                                                    delays[k]), delays[k]);
                gchar *act = g_strdup_printf("win.delay::%d", delays[k]);
                g_menu_append(sub, l, act);
                g_free(act);
                g_free(l);
            }
            g_menu_append_submenu(s, _("Slideshow _Delay"), G_MENU_MODEL(sub));
            g_object_unref(sub);
        } else {
            g_menu_append_section(m, NULL, G_MENU_MODEL(s));
            g_object_unref(s);
            s = g_menu_new();
        }
    }
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    return G_MENU_MODEL(m);
}

/* ---------- window ---------- */

static GtkWidget *header_button(const char *icon, const char *tip, const char *action) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(b, tip);
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    return b;
}

/* Closing: unsaved changes first */
static gboolean on_delete(GtkWidget *w, GdkEvent *e, gpointer data) {
    (void)w; (void)e; (void)data;
    return !leave_ok();
}

static void on_destroy(GtkWidget *w, gpointer data) {
    (void)w; (void)data;
    toolbar = lbl_sel = NULL;
    guint *timers[] = { &hide_timer, &slide_timer, &title_idle };
    for (guint i = 0; i < G_N_ELEMENTS(timers); i++) {
        if (*timers[i]) g_source_remove(*timers[i]);
        *timers[i] = 0;
    }
    image_free();
    win = NULL;
}

static void build_window(void) {
    win = gtk_application_window_new(app);
    gtk_widget_set_name(win, "lxtaz-image");
    gtk_window_set_icon_name(GTK_WINDOW(win), "lxtaz-image");
    gtk_window_set_default_size(GTK_WINDOW(win), WIN_W, WIN_H);
    g_action_map_add_action_entries(G_ACTION_MAP(win), win_actions,
                                    G_N_ELEMENTS(win_actions), NULL);
    gchar *d = g_strdup_printf("%d", slide_secs);
    g_simple_action_set_state(G_SIMPLE_ACTION(
        g_action_map_lookup_action(G_ACTION_MAP(win), "delay")),
        g_variant_new_string(d));
    g_free(d);
    static const struct { const char *action, *accels[3]; } accels[] = {
        { "win.open", { "<Primary>o", NULL } },
        { "win.fullscreen", { "F11", NULL } },
        { "win.slideshow", { "F5", NULL } },
        { "win.save", { "<Primary>s", NULL } },
        { "win.save-as", { "<Primary><Shift>s", NULL } },
        { "win.shortcuts", { "F1", "<Primary>question", NULL } },
    };
    for (guint k = 0; k < G_N_ELEMENTS(accels); k++)
        gtk_application_set_accels_for_action(app, accels[k].action, accels[k].accels);

    /* header bar: open, previous, next, fullscreen | name | edit, menu */
    hbar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hbar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(win), hbar);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hbar),
        header_button("document-open-symbolic", _("Open"), "win.open"));
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(nav), "linked");
    btn_prev = header_button("go-previous-symbolic", _("Previous image"), "win.prev");
    btn_next = header_button("go-next-symbolic", _("Next image"), "win.next");
    gtk_box_pack_start(GTK_BOX(nav), btn_prev, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav), btn_next, FALSE, FALSE, 0);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hbar), nav);
    GtkWidget *menu_btn = gtk_menu_button_new();
    gtk_button_set_image(GTK_BUTTON(menu_btn),
        gtk_image_new_from_icon_name("open-menu-symbolic", GTK_ICON_SIZE_BUTTON));
    menu_model = build_menu();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_btn), menu_model);
    gtk_widget_set_focus_on_click(menu_btn, FALSE);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hbar), menu_btn);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hbar),
        header_button("view-fullscreen-symbolic", _("Fullscreen"), "win.fullscreen"));
    GtkWidget *edit_btn = gtk_toggle_button_new();
    gtk_button_set_image(GTK_BUTTON(edit_btn),
        gtk_image_new_from_icon_name("document-edit-symbolic", GTK_ICON_SIZE_BUTTON));
    gtk_widget_set_tooltip_text(edit_btn, _("Edit mode (E)"));
    gtk_widget_set_focus_on_click(edit_btn, FALSE);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(edit_btn), "win.edit");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hbar), edit_btn);

    area = gtk_drawing_area_new();
    gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                          GDK_BUTTON1_MOTION_MASK | GDK_POINTER_MOTION_MASK |
                          GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(area, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(area, "size-allocate", G_CALLBACK(on_area_size), NULL);
    g_signal_connect(area, "button-press-event", G_CALLBACK(on_button), NULL);
    g_signal_connect(area, "button-release-event", G_CALLBACK(on_button), NULL);
    g_signal_connect(area, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    g_signal_connect(area, "scroll-event", G_CALLBACK(on_scroll), NULL);
    vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);    /* edit bar, image */
    gtk_box_pack_start(GTK_BOX(vbox), area, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(win), vbox);

    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), NULL);
    g_signal_connect(win, "delete-event", G_CALLBACK(on_delete), NULL);
    g_signal_connect(win, "window-state-event", G_CALLBACK(on_window_state), NULL);
    g_signal_connect(win, "destroy", G_CALLBACK(on_destroy), NULL);
    gtk_drag_dest_set(win, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(win);
    g_signal_connect(win, "drag-data-received", G_CALLBACK(on_drop), NULL);

    title_queue();
    gtk_widget_show_all(win);
}

/* ---------- application ---------- */

static void on_activate(GApplication *a, gpointer data) {
    (void)a; (void)data;
    gboolean fresh = !win;
    if (fresh) build_window();
    gtk_window_present(GTK_WINDOW(win));
    if (fresh && opt_full) gtk_window_fullscreen(GTK_WINDOW(win));
}

static int on_local_options(GApplication *a, GVariantDict *opts, gpointer data) {
    (void)a; (void)data;
    opt_full = g_variant_dict_contains(opts, "fullscreen");
    opt_slide = g_variant_dict_contains(opts, "slideshow");
    return -1;
}

static void on_open(GApplication *a, GFile **files, int n, const char *hint,
                    gpointer data) {
    (void)hint; (void)data;
    on_activate(a, NULL);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    for (int i = 0; i < n; i++) {
        gchar *p = g_file_get_path(files[i]);
        if (p) g_ptr_array_add(paths, p);
        else g_printerr("lxtaz-image: not a local file, skipped\n");
    }
    open_paths(paths);
    if (opt_slide) slideshow_set(TRUE);
    opt_slide = FALSE;
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    g_set_prgname("lxtaz-image");
    g_set_application_name(_("LXTaz Image"));
    /* A fixed threshold: glibc raises it after a big free, and the next
     * photo would then stay in the heap once closed. */
    mallopt(M_MMAP_THRESHOLD, 1024 * 1024);
    load_settings();

    app = gtk_application_new(APP_ID,
        G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE);
    g_application_add_main_option(G_APPLICATION(app), "fullscreen", 'f', 0,
        G_OPTION_ARG_NONE, _("Start in fullscreen"), NULL);
    g_application_add_main_option(G_APPLICATION(app), "slideshow", 's', 0,
        G_OPTION_ARG_NONE, _("Start the slideshow"), NULL);
    g_signal_connect(app, "handle-local-options", G_CALLBACK(on_local_options), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
    int r = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return r;
}
