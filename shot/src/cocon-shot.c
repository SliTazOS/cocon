/* cocon-shot — screenshot tool for the SliTaz LXDE/Openbox desktop (GTK3).
 *
 * Grabs the whole screen, the active window or a mouse-picked area, then
 * shows a small preview window to save, copy or open the image. Replaces
 * the `mtpaint -s` Print keybind (a whole paint program for one grab).
 * Works on any X11 desktop; Wayland would need xdg-desktop-portal.
 *
 * Usage:
 *   cocon-shot                 options window: delay + Screen / Window / Area buttons
 *   cocon-shot -f|--full       grab the whole screen
 *   cocon-shot -w|--window     grab the active window (with its frame)
 *   cocon-shot -a|--area       drag a rectangle (Escape or right click cancels)
 *     -d|--delay N             wait N seconds first
 *     -o|--output FILE         save to FILE (.png or .jpg), no preview
 *     -c|--clipboard           copy to the clipboard, no preview
 *
 * How: everything is read from the X root window (own cairo xlib
 * surface per grab, see grab_root()). Window mode crops the root grab to the
 * frame extents of _NET_ACTIVE_WINDOW; area mode freezes the root grab in
 * a fullscreen popup and lets the user drag a rubber band on it.
 *
 * Clipboard: X selections die with their owner. Unless a clipboard
 * manager takes the image (gtk_clipboard_store), the process stays alive,
 * hidden, until another application owns the clipboard.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3 only (already on SliTaz LXDE).
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <cairo-xlib.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-shot"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define HIDE_WAIT_MS 300  /* let the WM unmap our window and repaint below */
#define PREVIEW_W    720  /* max thumbnail, shrunk on small screens */
#define PREVIEW_H    450

typedef enum { MODE_FULL, MODE_WINDOW, MODE_AREA } Mode;

static Mode opt_mode = MODE_FULL;
static int opt_delay = 0;
static gchar *opt_output = NULL;
static gboolean opt_clip = FALSE;
static gboolean opt_dialog = TRUE;  /* no mode given: start with the options dialog */

static GdkPixbuf *shot = NULL;       /* last capture */
static GtkWidget *preview = NULL;    /* preview window, reused on retake */
static GtkWidget *pv_image, *pv_name, *pv_folder, *pv_status;
static int pv_w = PREVIEW_W, pv_h = PREVIEW_H;
static int exit_code = 0;              /* 1 = cancelled or failed */
static gboolean clip_serving = FALSE; /* we own a copied image */

static gboolean dbg(void) {
    return getenv("COCON_SHOT_DEBUG") != NULL;
}

static void options_dialog(void);
static void preview_show(void);

/* ---------- capture ---------- */

/* Own cairo surface on the root window, destroyed after each grab:
 * gdk_pixbuf_get_from_window() reuses GDK's cached root surface, and a
 * second grab in the same process (Retake) trips a cairo snapshot
 * assertion on it. */
static GdkPixbuf *grab_root(void) {
    GdkWindow *root = gdk_get_default_root_window();
    int w = gdk_window_get_width(root), h = gdk_window_get_height(root);
    if (dbg())
        g_printerr("cocon-shot: root %dx%d\n", w, h);
    cairo_surface_t *cs = cairo_xlib_surface_create(
        gdk_x11_display_get_xdisplay(gdk_window_get_display(root)),
        GDK_WINDOW_XID(root),
        gdk_x11_visual_get_xvisual(gdk_window_get_visual(root)), w, h);
    GdkPixbuf *pb = gdk_pixbuf_get_from_surface(cs, 0, 0, w, h);
    cairo_surface_destroy(cs);
    return pb;
}

/* Copy of the root grab clipped to x,y,w,h (NULL if nothing left). */
static GdkPixbuf *crop(GdkPixbuf *src, int x, int y, int w, int h) {
    int sw = gdk_pixbuf_get_width(src), sh = gdk_pixbuf_get_height(src);
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sw) w = sw - x;
    if (y + h > sh) h = sh - y;
    if (w <= 0 || h <= 0)
        return NULL;
    GdkPixbuf *sub = gdk_pixbuf_new_subpixbuf(src, x, y, w, h);
    GdkPixbuf *copy = gdk_pixbuf_copy(sub);
    g_object_unref(sub);
    return copy;
}

/* Active window with its WM frame, cut out of the root grab so overlapping
 * or composited windows look exactly as on screen. Falls back to the whole
 * screen when no window is active (empty desktop). */
static GdkPixbuf *grab_window(GdkPixbuf *root_pb) {
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GdkWindow *win = gdk_screen_get_active_window(gdk_screen_get_default());
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (!win) {
        if (dbg())
            g_printerr("cocon-shot: no active window, full screen\n");
        return g_object_ref(root_pb);
    }
    GdkRectangle r;
    gdk_window_get_frame_extents(win, &r);
    g_object_unref(win);
    if (dbg())
        g_printerr("cocon-shot: window %dx%d+%d+%d\n", r.width, r.height, r.x, r.y);
    GdkPixbuf *pb = crop(root_pb, r.x, r.y, r.width, r.height);
    return pb ? pb : g_object_ref(root_pb);
}

/* ---------- area picker ---------- */

typedef struct {
    GtkWidget *win;
    GdkPixbuf *root_pb;
    gboolean dragging;
    double x0, y0, x1, y1;
    int grab_tries;
} Area;

static void got_shot(GdkPixbuf *pb);

static void area_rect(Area *a, int *x, int *y, int *w, int *h) {
    *x = (int)MIN(a->x0, a->x1);
    *y = (int)MIN(a->y0, a->y1);
    *w = (int)ABS(a->x1 - a->x0);
    *h = (int)ABS(a->y1 - a->y0);
}

static void area_finish(Area *a, GdkPixbuf *pb) {
    gdk_seat_ungrab(gdk_display_get_default_seat(gdk_display_get_default()));
    gtk_widget_destroy(a->win);
    g_object_unref(a->root_pb);
    g_free(a);
    got_shot(pb);
}

static gboolean area_draw(GtkWidget *w, cairo_t *cr, gpointer u) {
    (void)w;
    Area *a = u;
    gdk_cairo_set_source_pixbuf(cr, a->root_pb, 0, 0);
    cairo_paint(cr);

    /* Dim everything but the selection (even-odd: the hole stays clear). */
    int x, y, rw, rh;
    area_rect(a, &x, &y, &rw, &rh);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, 0, 0, gdk_pixbuf_get_width(a->root_pb),
                    gdk_pixbuf_get_height(a->root_pb));
    if (a->dragging)
        cairo_rectangle(cr, x, y, rw, rh);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
    cairo_fill(cr);
    if (!a->dragging)
        return TRUE;

    /* SliTaz orange frame + size label above the rectangle. */
    cairo_set_source_rgb(cr, 0xf0 / 255.0, 0x96 / 255.0, 0x09 / 255.0);
    cairo_set_line_width(cr, 2);
    cairo_rectangle(cr, x - 1, y - 1, rw + 2, rh + 2);
    cairo_stroke(cr);
    gchar *txt = g_strdup_printf("%d × %d", rw, rh);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 13);
    cairo_text_extents_t te;
    cairo_text_extents(cr, txt, &te);
    double ty = y > 26 ? y - 8 : y + rh + 20;
    cairo_set_source_rgba(cr, 0, 0, 0, 0.7);
    cairo_rectangle(cr, x, ty - te.height - 6, te.x_advance + 12, te.height + 10);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, x + 6, ty);
    cairo_show_text(cr, txt);
    g_free(txt);
    return TRUE;
}

static gboolean area_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    Area *a = u;
    if (e->button == 3) {
        area_finish(a, NULL);
        return TRUE;
    }
    if (e->button != 1)
        return FALSE;
    a->dragging = TRUE;
    a->x0 = a->x1 = e->x;
    a->y0 = a->y1 = e->y;
    gtk_widget_queue_draw(a->win);
    return TRUE;
}

static gboolean area_motion(GtkWidget *w, GdkEventMotion *e, gpointer u) {
    (void)w;
    Area *a = u;
    if (!a->dragging)
        return FALSE;
    a->x1 = e->x;
    a->y1 = e->y;
    gtk_widget_queue_draw(a->win);
    return TRUE;
}

static gboolean area_release(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    Area *a = u;
    if (e->button != 1 || !a->dragging)
        return FALSE;
    a->x1 = e->x;
    a->y1 = e->y;
    int x, y, rw, rh;
    area_rect(a, &x, &y, &rw, &rh);
    if (rw < 4 || rh < 4) {
        /* A click, not a drag: keep picking. */
        a->dragging = FALSE;
        gtk_widget_queue_draw(a->win);
        return TRUE;
    }
    area_finish(a, crop(a->root_pb, x, y, rw, rh));
    return TRUE;
}

static gboolean area_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w;
    if (e->keyval == GDK_KEY_Escape) {
        area_finish(u, NULL);
        return TRUE;
    }
    return FALSE;
}

/* The popup has no WM focus: grab pointer + keyboard. Openbox may still
 * hold its own keyboard grab while the Print key is down, so retry. */
static gboolean area_grab(gpointer u) {
    Area *a = u;
    GdkWindow *gw = gtk_widget_get_window(a->win);
    GdkCursor *cur = gdk_cursor_new_from_name(gdk_display_get_default(), "crosshair");
    GdkGrabStatus st = gdk_seat_grab(
        gdk_display_get_default_seat(gdk_display_get_default()), gw,
        GDK_SEAT_CAPABILITY_ALL, TRUE, cur, NULL, NULL, NULL);
    if (cur)
        g_object_unref(cur);
    if (st == GDK_GRAB_SUCCESS)
        return G_SOURCE_REMOVE;
    if (++a->grab_tries < 40)
        return G_SOURCE_CONTINUE;
    g_printerr("cocon-shot: %s\n", _("cannot grab the mouse and keyboard"));
    area_finish(a, NULL);
    return G_SOURCE_REMOVE;
}

static void area_pick(GdkPixbuf *root_pb) {
    Area *a = g_new0(Area, 1);
    a->root_pb = g_object_ref(root_pb);
    /* Override-redirect popup: covers panels and docks, no WM animation. */
    a->win = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_name(a->win, "cocon-shot");
    gtk_window_move(GTK_WINDOW(a->win), 0, 0);
    gtk_window_set_default_size(GTK_WINDOW(a->win),
        gdk_pixbuf_get_width(root_pb), gdk_pixbuf_get_height(root_pb));
    GtkWidget *da = gtk_drawing_area_new();
    gtk_widget_add_events(da, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                              GDK_POINTER_MOTION_MASK);
    g_signal_connect(da, "draw", G_CALLBACK(area_draw), a);
    g_signal_connect(da, "button-press-event", G_CALLBACK(area_press), a);
    g_signal_connect(da, "motion-notify-event", G_CALLBACK(area_motion), a);
    g_signal_connect(da, "button-release-event", G_CALLBACK(area_release), a);
    g_signal_connect(a->win, "key-press-event", G_CALLBACK(area_key), a);
    gtk_container_add(GTK_CONTAINER(a->win), da);
    gtk_widget_show_all(a->win);
    g_timeout_add(25, area_grab, a);
}

/* ---------- capture dispatch ---------- */

static gboolean do_capture(gpointer u) {
    (void)u;
    GdkPixbuf *root_pb = grab_root();
    if (!root_pb) {
        g_printerr("cocon-shot: %s\n", _("cannot read the screen"));
        got_shot(NULL);
        return G_SOURCE_REMOVE;
    }
    switch (opt_mode) {
    case MODE_AREA:
        area_pick(root_pb);  /* async: ends in got_shot() */
        break;
    case MODE_WINDOW:
        got_shot(grab_window(root_pb));
        break;
    default:
        got_shot(g_object_ref(root_pb));
        break;
    }
    g_object_unref(root_pb);
    return G_SOURCE_REMOVE;
}

/* hidden: one of our windows was just hidden, give the WM time to repaint. */
static void start_capture(gboolean hidden) {
    guint ms = (guint)opt_delay * 1000 + (hidden ? HIDE_WAIT_MS : 0);
    if (ms)
        g_timeout_add(ms, do_capture, NULL);
    else
        do_capture(NULL);
}

/* ---------- save / clipboard ---------- */

static const char *pixbuf_type(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot && (g_ascii_strcasecmp(dot, ".jpg") == 0 ||
                g_ascii_strcasecmp(dot, ".jpeg") == 0))
        return "jpeg";
    return "png";
}

static gboolean save_to(const char *path, GError **err) {
    const char *type = pixbuf_type(path);
    if (strcmp(type, "jpeg") == 0)
        return gdk_pixbuf_save(shot, path, type, err, "quality", "90", NULL);
    return gdk_pixbuf_save(shot, path, type, err, NULL);
}

static gchar *default_dir(void) {
    const char *pics = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    if (pics && g_file_test(pics, G_FILE_TEST_IS_DIR))
        return g_strdup(pics);
    gchar *img = g_build_filename(g_get_home_dir(), "Images", NULL);
    if (g_file_test(img, G_FILE_TEST_IS_DIR))
        return img;
    g_free(img);
    return g_strdup(g_get_home_dir());
}

static gchar *default_name(void) {
    GDateTime *now = g_date_time_new_now_local();
    gchar *stamp = g_date_time_format(now, "%Y-%m-%d-%H%M%S");
    /* Translators: file name prefix, keep it short and without spaces. */
    gchar *name = g_strdup_printf("%s-%s.png", _("Screenshot"), stamp);
    g_free(stamp);
    g_date_time_unref(now);
    return name;
}

/* Still the clipboard owner? gdk only knows owners that are our windows. */
static gboolean clip_owned(void) {
    return gdk_selection_owner_get(GDK_SELECTION_CLIPBOARD) != NULL;
}

/* Our copy was replaced (another app, or a clipboard manager took it):
 * nothing left to serve, leave if the preview is gone. */
static void clip_check(void) {
    if (!clip_serving || clip_owned())
        return;
    clip_serving = FALSE;
    if (dbg())
        g_printerr("cocon-shot: clipboard taken over\n");
    if (!preview || !gtk_widget_get_visible(preview))
        gtk_main_quit();
}

static void clip_owner_change(GtkClipboard *cb, GdkEvent *e, gpointer u) {
    (void)cb; (void)e; (void)u;
    clip_check();
}

static gboolean clip_check_idle(gpointer u) {
    (void)u;
    clip_check();
    return G_SOURCE_REMOVE;
}

static void copy_shot(void) {
    static gboolean connected = FALSE;
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!connected) {
        g_signal_connect(cb, "owner-change", G_CALLBACK(clip_owner_change), NULL);
        connected = TRUE;
    }
    gtk_clipboard_set_image(cb, shot);
    gtk_clipboard_store(cb);  /* hands a copy to a clipboard manager, if any */
    clip_serving = TRUE;
    g_timeout_add(500, clip_check_idle, NULL);
}

/* Leave now, or stay hidden while we still serve a copied image. */
static void quit_or_serve(void) {
    if (preview)
        gtk_widget_hide(preview);
    if (clip_serving && clip_owned()) {
        if (dbg())
            g_printerr("cocon-shot: serving the clipboard\n");
        return;
    }
    gtk_main_quit();
}

/* ---------- preview window ---------- */

static void pv_status_set(const char *msg) {
    gtk_label_set_text(GTK_LABEL(pv_status), msg);
}

/* Full path from the name entry + folder button, ".png" added if no type. */
static gchar *pv_path(void) {
    const char *name = gtk_entry_get_text(GTK_ENTRY(pv_name));
    if (!name || !name[0])
        return NULL;
    gchar *dir = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(pv_folder));
    if (!dir)
        dir = default_dir();
    gchar *path = g_build_filename(dir, name, NULL);
    g_free(dir);
    const char *dot = strrchr(name, '.');
    if (!dot || (g_ascii_strcasecmp(dot, ".png") && g_ascii_strcasecmp(dot, ".jpg") &&
                 g_ascii_strcasecmp(dot, ".jpeg"))) {
        gchar *p = g_strconcat(path, ".png", NULL);
        g_free(path);
        path = p;
    }
    return path;
}

static gboolean confirm_overwrite(const char *path) {
    gchar *base = g_path_get_basename(path);
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(preview), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        _("A file named \"%s\" already exists. Replace it?"), base);
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Cancel"), GTK_RESPONSE_CANCEL,
                           _("_Replace"), GTK_RESPONSE_ACCEPT, NULL);
    int r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    g_free(base);
    return r == GTK_RESPONSE_ACCEPT;
}

/* Saved path (caller frees) or NULL, with the error shown in the status line. */
static gchar *pv_save(void) {
    gchar *path = pv_path();
    if (!path) {
        pv_status_set(_("Please enter a file name."));
        return NULL;
    }
    if (g_file_test(path, G_FILE_TEST_EXISTS) && !confirm_overwrite(path)) {
        g_free(path);
        return NULL;
    }
    GError *err = NULL;
    if (!save_to(path, &err)) {
        gchar *msg = g_strdup_printf(_("Cannot save: %s"), err->message);
        pv_status_set(msg);
        g_free(msg);
        g_error_free(err);
        g_free(path);
        return NULL;
    }
    g_print("%s\n", path);
    return path;
}

static void on_save(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    gchar *path = pv_save();
    if (!path)
        return;
    g_free(path);
    quit_or_serve();
}

static void on_copy(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    copy_shot();
    pv_status_set(_("Copied to the clipboard."));
}

static void on_open(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    GtkWidget *d = gtk_app_chooser_dialog_new_for_content_type(
        GTK_WINDOW(preview), GTK_DIALOG_MODAL, "image/png");
    gtk_app_chooser_dialog_set_heading(GTK_APP_CHOOSER_DIALOG(d),
        _("Save the screenshot and open it with:"));
    GAppInfo *app = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK)
        app = gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(d));
    gtk_widget_destroy(d);
    if (!app)
        return;
    gchar *path = pv_save();
    if (path) {
        GFile *f = g_file_new_for_path(path);
        GList *files = g_list_append(NULL, f);
        GError *err = NULL;
        if (g_app_info_launch(app, files, NULL, &err)) {
            quit_or_serve();
        } else {
            pv_status_set(err->message);
            g_error_free(err);
        }
        g_list_free(files);
        g_object_unref(f);
        g_free(path);
    }
    g_object_unref(app);
}

static void on_retake(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    gtk_widget_hide(preview);
    options_dialog();
}

static gboolean pv_delete(GtkWidget *w, GdkEvent *e, gpointer u) {
    (void)w; (void)e; (void)u;
    quit_or_serve();
    return TRUE;  /* keep the widget, quit_or_serve() hid it */
}

static gboolean pv_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w; (void)u;
    if (e->keyval == GDK_KEY_Escape) {
        quit_or_serve();
        return TRUE;
    }
    return FALSE;
}

static GtkWidget *pv_button(GtkWidget *box, const char *label, const char *icon,
        GCallback cb) {
    GtkWidget *b = gtk_button_new_with_mnemonic(label);
    if (icon) {
        gtk_button_set_image(GTK_BUTTON(b),
            gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON));
        gtk_button_set_always_show_image(GTK_BUTTON(b), TRUE);
    }
    g_signal_connect(b, "clicked", cb, NULL);
    gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
    return b;
}

static void preview_build(void) {
    preview = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(preview, "cocon-shot");
    gtk_window_set_title(GTK_WINDOW(preview), _("Screenshot"));
    gtk_window_set_icon_name(GTK_WINDOW(preview), "cocon-shot");
    gtk_window_set_resizable(GTK_WINDOW(preview), FALSE);
    gtk_window_set_position(GTK_WINDOW(preview), GTK_WIN_POS_CENTER);
    g_signal_connect(preview, "delete-event", G_CALLBACK(pv_delete), NULL);
    g_signal_connect(preview, "key-press-event", G_CALLBACK(pv_key), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(box), 22);
    gtk_container_add(GTK_CONTAINER(preview), box);

    GtkWidget *frame = gtk_frame_new(NULL);
    /* Keep the window on screen on old 1024x600 netbooks. */
    GdkWindow *root = gdk_get_default_root_window();
    pv_w = MIN(PREVIEW_W, gdk_window_get_width(root) * 65 / 100);
    pv_h = MIN(PREVIEW_H, gdk_window_get_height(root) * 50 / 100);
    pv_image = gtk_image_new();
    gtk_widget_set_size_request(pv_image, pv_w, pv_h);
    gtk_container_add(GTK_CONTAINER(frame), pv_image);
    gtk_box_pack_start(GTK_BOX(box), frame, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    GtkWidget *l = gtk_label_new_with_mnemonic(_("_Name:"));
    gtk_widget_set_halign(l, GTK_ALIGN_END);
    pv_name = gtk_entry_new();
    gtk_widget_set_hexpand(pv_name, TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(pv_name), TRUE);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), pv_name);
    gtk_grid_attach(GTK_GRID(grid), l, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), pv_name, 1, 0, 1, 1);
    l = gtk_label_new(_("Folder:"));
    gtk_widget_set_halign(l, GTK_ALIGN_END);
    pv_folder = gtk_file_chooser_button_new(_("Save in folder"),
                                            GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
    gchar *dir = default_dir();
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(pv_folder), dir);
    g_free(dir);
    gtk_grid_attach(GTK_GRID(grid), l, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), pv_folder, 1, 1, 1, 1);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);

    pv_status = gtk_label_new(NULL);
    gtk_widget_set_halign(pv_status, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(pv_status), "dim-label");
    gtk_box_pack_start(GTK_BOX(box), pv_status, FALSE, FALSE, 0);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    pv_button(row, _("_Retake"), "view-refresh", G_CALLBACK(on_retake));
    pv_button(row, _("_Copy"), "edit-copy", G_CALLBACK(on_copy));
    pv_button(row, _("_Open with..."), "document-open", G_CALLBACK(on_open));
    GtkWidget *save = gtk_button_new_with_mnemonic(_("_Save"));
    gtk_button_set_image(GTK_BUTTON(save),
        gtk_image_new_from_icon_name("document-save", GTK_ICON_SIZE_BUTTON));
    gtk_button_set_always_show_image(GTK_BUTTON(save), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(save), "suggested-action");
    gtk_widget_set_can_default(save, TRUE);
    g_signal_connect(save, "clicked", G_CALLBACK(on_save), NULL);
    gtk_box_pack_end(GTK_BOX(row), save, FALSE, FALSE, 0);
    gtk_window_set_default(GTK_WINDOW(preview), save);
}

static void preview_show(void) {
    if (!preview)
        preview_build();
    int w = gdk_pixbuf_get_width(shot), h = gdk_pixbuf_get_height(shot);
    double s = MIN(1.0, MIN((double)pv_w / w, (double)pv_h / h));
    GdkPixbuf *thumb = gdk_pixbuf_scale_simple(shot, MAX(1, (int)(w * s)),
        MAX(1, (int)(h * s)), GDK_INTERP_BILINEAR);
    gtk_image_set_from_pixbuf(GTK_IMAGE(pv_image), thumb);
    g_object_unref(thumb);
    gchar *name = default_name();
    gtk_entry_set_text(GTK_ENTRY(pv_name), name);
    g_free(name);
    gchar *info = g_strdup_printf(_("%d × %d pixels"), w, h);
    pv_status_set(info);
    g_free(info);
    gtk_widget_show_all(preview);
    gtk_window_present(GTK_WINDOW(preview));
    gtk_widget_grab_focus(pv_name);
    /* Select the name without ".png" so typing replaces just that part. */
    gtk_editable_select_region(GTK_EDITABLE(pv_name), 0,
        (int)g_utf8_strlen(gtk_entry_get_text(GTK_ENTRY(pv_name)), -1) - 4);
}

/* ---------- result of a capture ---------- */

static void got_shot(GdkPixbuf *pb) {
    if (!pb) {
        /* Cancelled area or unreadable screen: back to the previous shot. */
        if (shot && !opt_output && !opt_clip) {
            preview_show();
        } else {
            exit_code = 1;
            gtk_main_quit();
        }
        return;
    }
    if (shot)
        g_object_unref(shot);
    shot = pb;
    if (opt_output) {
        GError *err = NULL;
        if (!save_to(opt_output, &err)) {
            g_printerr("cocon-shot: %s\n", err->message);
            g_error_free(err);
            exit(1);
        }
        gtk_main_quit();
    } else if (opt_clip) {
        copy_shot();
        quit_or_serve();
    } else {
        preview_show();
    }
}

/* ---------- options dialog (no mode given, or Retake) ---------- */

/* Plain GtkWindow + nested main loop rather than a GtkDialog: on first
 * launch there is no parent window, and GtkDialog warns about that. */
static int opt_response;

static void options_done(GtkWidget *w, gpointer u) {
    (void)w;
    opt_response = GPOINTER_TO_INT(u);
    gtk_main_quit();
}

static gboolean options_delete(GtkWidget *w, GdkEvent *e, gpointer u) {
    (void)w; (void)e; (void)u;
    options_done(NULL, GINT_TO_POINTER(0));
    return TRUE;
}

static gboolean options_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w; (void)u;
    if (e->keyval != GDK_KEY_Escape)
        return FALSE;
    options_done(NULL, GINT_TO_POINTER(0));
    return TRUE;
}

/* One big button per mode: a click captures right away. */
static GtkWidget *mode_button(const char *label, const char *icon, Mode m) {
    GtkWidget *b = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 32);
    GtkWidget *l = gtk_label_new_with_mnemonic(label);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), b);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(b), box);
    gtk_widget_set_size_request(b, 160, 90);
    /* response = mode + 1, 0 stays "cancel" */
    g_signal_connect(b, "clicked", G_CALLBACK(options_done), GINT_TO_POINTER(m + 1));
    return b;
}

static void options_dialog(void) {
    GtkWidget *d = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(d, "cocon-shot");
    gtk_window_set_title(GTK_WINDOW(d), _("Take a Screenshot"));
    gtk_window_set_icon_name(GTK_WINDOW(d), "cocon-shot");
    gtk_window_set_resizable(GTK_WINDOW(d), FALSE);
    gtk_window_set_position(GTK_WINDOW(d), GTK_WIN_POS_CENTER);
    if (preview)
        gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(preview));
    g_signal_connect(d, "delete-event", G_CALLBACK(options_delete), NULL);
    g_signal_connect(d, "key-press-event", G_CALLBACK(options_key), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_container_set_border_width(GTK_CONTAINER(box), 24);
    gtk_container_add(GTK_CONTAINER(d), box);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(row), gtk_label_new(_("Delay:")), FALSE, FALSE, 0);
    GtkWidget *spin = gtk_spin_button_new_with_range(0, 60, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), opt_delay);
    gtk_box_pack_start(GTK_BOX(row), spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), gtk_label_new(_("seconds")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);

    GtkWidget *modes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_box_set_homogeneous(GTK_BOX(modes), TRUE);
    GtkWidget *full = mode_button(_("_Screen"), "video-display", MODE_FULL);
    GtkWidget *win = mode_button(_("_Window"), "preferences-system-windows", MODE_WINDOW);
    GtkWidget *area = mode_button(_("_Area"), "edit-select-all", MODE_AREA);
    gtk_box_pack_start(GTK_BOX(modes), full, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(modes), win, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(modes), area, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), modes, FALSE, FALSE, 0);

    GtkWidget *cancel = gtk_button_new_with_mnemonic(_("_Cancel"));
    gtk_widget_set_halign(cancel, GTK_ALIGN_END);
    g_signal_connect(cancel, "clicked", G_CALLBACK(options_done), GINT_TO_POINTER(0));
    gtk_box_pack_start(GTK_BOX(box), cancel, FALSE, FALSE, 0);

    gtk_widget_show_all(d);
    /* Last used mode has the focus: Enter repeats it. */
    gtk_widget_grab_focus(opt_mode == MODE_AREA ? area :
                          opt_mode == MODE_WINDOW ? win : full);
    opt_response = 0;
    gtk_main();
    opt_delay = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin));
    gtk_widget_destroy(d);
    if (opt_response) {
        opt_mode = (Mode)(opt_response - 1);
        start_capture(TRUE);
    } else {
        got_shot(NULL);  /* back to the preview, or quit */
    }
}

static gboolean capture_idle(gpointer u) {
    (void)u;
    start_capture(FALSE);
    return G_SOURCE_REMOVE;
}

static gboolean options_idle(gpointer u) {
    (void)u;
    options_dialog();
    return G_SOURCE_REMOVE;
}

static gboolean opt_full = FALSE, opt_win = FALSE, opt_area = FALSE;

static GOptionEntry entries[] = {
    { "full", 'f', 0, G_OPTION_ARG_NONE, &opt_full, N_("Grab the whole screen"), NULL },
    { "window", 'w', 0, G_OPTION_ARG_NONE, &opt_win, N_("Grab the active window"), NULL },
    { "area", 'a', 0, G_OPTION_ARG_NONE, &opt_area, N_("Select an area with the mouse"), NULL },
    { "delay", 'd', 0, G_OPTION_ARG_INT, &opt_delay, N_("Wait N seconds before the capture"), "N" },
    { "output", 'o', 0, G_OPTION_ARG_FILENAME, &opt_output,
      N_("Save to FILE (.png or .jpg), no preview"), N_("FILE") },
    { "clipboard", 'c', 0, G_OPTION_ARG_NONE, &opt_clip,
      N_("Copy to the clipboard, no preview"), NULL },
    { NULL, 0, 0, 0, NULL, NULL, NULL }
};

int main(int argc, char *argv[]) {
    g_setenv("NO_AT_BRIDGE", "1", TRUE); /* no a11y bus on SliTaz, avoids warning */
    /* No dconf on SliTaz: GtkFileChooser falls back to the memory GSettings
     * backend and says so on every start. Ask for it explicitly. */
    g_setenv("GSETTINGS_BACKEND", "memory", FALSE);
    /* Same locale fallback as cocon-logout: a missing locale makes GTK
     * warn on every start, plain C is better than a bogus LANG. */
    if (!setlocale(LC_ALL, "")) {
        unsetenv("LANG");
        unsetenv("LC_ALL");
        unsetenv("LANGUAGE");
        setlocale(LC_ALL, "C");
    }
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    GError *err = NULL;
    if (!gtk_init_with_args(&argc, &argv,
            _("- take a screenshot (no mode: options dialog)"),
            entries, GETTEXT_PACKAGE, &err)) {
        g_printerr("cocon-shot: %s\n", err ? err->message : _("cannot open display"));
        return 1;
    }
    opt_delay = CLAMP(opt_delay, 0, 3600);
    if (opt_full || opt_win || opt_area) {
        opt_mode = opt_area ? MODE_AREA : opt_win ? MODE_WINDOW : MODE_FULL;
        opt_dialog = FALSE;
    }
    /* -o / -c alone mean "whole screen now", like scrot. */
    if (opt_output || opt_clip)
        opt_dialog = FALSE;

    if (opt_dialog)
        g_idle_add(options_idle, NULL);
    else
        g_idle_add(capture_idle, NULL);
    gtk_main();
    return exit_code;
}
