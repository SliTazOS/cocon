/* cocon-dock — bottom dock launcher for SliTaz + LXDE/Openbox.
 *
 * - Centered bottom bar with big icons (default 48px) for "favorite" apps.
 * - Favorites are shared with cocon-dash: one desktop-id per line in
 *   ~/.config/cocon/favorites, live-reloaded on both sides (GFileMonitor).
 * - Autohide (daemon mode): shown when no normal window is mapped on the
 *   current desktop, hidden otherwise; touching the bottom edge with the
 *   pointer reveals it. Pure overlay: no strut, maximized windows keep
 *   their geometry (EWMH polling over Xlib; XInput2 raw events only to
 *   notice a click outside, through libXi which gtk+3 already pulls in).
 * - Single-instance via GtkApplication: `cocon-dock --toggle` etc.
 * - `cocon-dock --daemon`: background + autohide loop (XDG autostart).
 * - Settings (on/off, icon size, favorites) are in cocon-prefs, page Dock:
 *   `cocon-dock --prefs` and the right-click Preferences open it. Off is
 *   `enabled=false` in ~/.config/cocon/dock.conf: the daemon then exits.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, glib, X11, libXi.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: OpenCode
 * Reviewer: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <gio/gdesktopappinfo.h>
#include <gdk/gdkx.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <malloc.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/XInput2.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-dock"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID "org.slitaz.cocon.dock"
#define POLL_MS 200
#define EDGE_PX 4           /* pointer within EDGE_PX of screen bottom = reveal */
#define HOLD_PX 140         /* dock zone: pointer this close to bottom keeps it */
#define HOLD_MS 2500        /* grace period after the pointer leaves the zone */
#define CLICK_HOLD_MS 600   /* bridge launch flicker after an icon click */
#define CLICK_MOVE_PX 5     /* press and release further apart = a drag */
#define SIZE_MIN 32
#define SIZE_MAX 96
#define SIZE_DEFAULT 48
#define PANEL_HEIGHT_MIN 24
#define PANEL_HEIGHT_MAX 48
#define PANEL_HEIGHT_DEFAULT 30
#define DOCK_GAP 10         /* gap between the dock and the screen/panel edge */

typedef struct {
    GAppInfo  *info;        /* owned ref */
    char      *id;          /* desktop-id, e.g. "midori.desktop" */
    char      *name;
    char      *comment;
    GIcon     *icon;        /* owned ref (may be NULL) */
    GtkWidget *btn;         /* dock button (our ref while attached) */
} CoconFav;

/* Last resort when no favorites file exists (same list as
 * data/favorites). In-memory only: the user file is written on the first
 * change. Both browsers: each flavor has one, a missing app is not shown. */
static const char *DEFAULT_FAVS[] = {
    "tazterm.desktop",
    "cocon-files.desktop",
    "firefox-official.desktop",
    "toile.desktop",
    "tazhelper.desktop",
    "filature-report.desktop",
    NULL
};

static GtkApplication *g_app;
static GtkWidget *g_win, *g_box;
static GPtrArray *g_apps;           /* CoconFav* (all visible apps) */
static GPtrArray *g_order;          /* CoconFav* in favorites order (no ownership) */
static int g_icon_size = SIZE_DEFAULT;
static gboolean g_daemon = FALSE;
static gboolean g_shown = FALSE;
static gint64 g_hold_until = 0;     /* monotonic: revealed bar stays till then */
static gboolean g_pending_hide = FALSE; /* icon clicked: hide once its window maps */
static gboolean g_size_cli = FALSE; /* --size given: file changes ignored */
static gboolean g_panel_bottom = FALSE; /* panel.conf [panel] bottom */
static int g_panel_h = PANEL_HEIGHT_DEFAULT;
static Display *g_xdpy = NULL;
static int g_xi_opcode = -1;        /* XInput2 opcode, -1 when unavailable */
static gboolean g_menu_open = FALSE; /* dock popup menu: ignore outside presses */
static gboolean g_press_valid = FALSE; /* press outside, waiting for release */
static int g_press_x, g_press_y;    /* root coords of that press */
static gint64 g_press_time;         /* monotonic, to forget a lost release */
static guint g_press_button;
static int g_ptr_x, g_ptr_y;        /* last raw motion position */
static gboolean g_ptr_known = FALSE;
static GFileMonitor *g_fav_mon = NULL, *g_dir_mon = NULL, *g_conf_mon = NULL;
static GFileMonitor *g_panel_mon[2] = { NULL, NULL };
static guint g_fav_debounce = 0; /* coalesce monitor event bursts */
static guint g_apps_debounce = 0; /* same, for installed apps changes */
static void prefs_show(void);
static void dock_position(void);
static void dock_hide(void);
static gboolean pointer_in_zone(void);
static gboolean mapped_in_x(void);
static void dock_shape(void);

static gboolean dbg(void) {
    return getenv("COCON_DOCK_DEBUG") != NULL;
}

/* ---------- favorites file (~/.config/cocon/favorites) ---------- */

static char *fav_path(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "favorites", NULL);
}

static char *conf_path(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "dock.conf", NULL);
}

/* Ordered desktop-ids (dedup, "#" comments + blanks skipped) from the user
 * file, else /etc/xdg/cocon/favorites (the flavor's or the admin's, no
 * package ships it: updates never overwrite it), else the package default
 * /usr/share/cocon/favorites. NULL = none exists (DEFAULT_FAVS). */
static GPtrArray *favorites_read_ids(void) {
    char *p = fav_path();
    char *c = NULL;
    gboolean ok = g_file_get_contents(p, &c, NULL, NULL);
    g_free(p);
    const char * const *dirs = g_get_system_config_dirs();
    for (int i = 0; !ok && dirs[i]; i++) {
        p = g_build_filename(dirs[i], "cocon", "favorites", NULL);
        ok = g_file_get_contents(p, &c, NULL, NULL);
        g_free(p);
    }
    /* then the package default, /usr/share/cocon/favorites */
    const char * const *data = g_get_system_data_dirs();
    for (int i = 0; !ok && data[i]; i++) {
        p = g_build_filename(data[i], "cocon", "favorites", NULL);
        ok = g_file_get_contents(p, &c, NULL, NULL);
        g_free(p);
    }
    if (!ok) return NULL;
    GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    char **lines = g_strsplit(c, "\n", -1);
    g_free(c);
    for (int i = 0; lines[i]; i++) {
        g_strstrip(lines[i]);
        if (!lines[i][0] || lines[i][0] == '#') continue;
        char *base = g_path_get_basename(lines[i]); /* tolerate full paths */
        if (!g_str_has_suffix(base, ".desktop")) { g_free(base); continue; }
        if (!g_hash_table_contains(seen, base)) {
            g_hash_table_add(seen, g_strdup(base));
            g_ptr_array_add(ids, base);
        } else {
            g_free(base);
        }
    }
    g_strfreev(lines);
    g_hash_table_destroy(seen);
    return ids;
}

static void favorites_write_ids(GPtrArray *ids) {
    char *p = fav_path();
    char *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GString *gs = g_string_new(NULL);
    for (guint i = 0; i < ids->len; i++)
        g_string_append_printf(gs, "%s\n", (char *)ids->pdata[i]);
    g_file_set_contents(p, gs->str, -1, NULL);
    g_string_free(gs, TRUE);
    g_free(p);
}

static CoconFav *find_app(const char *id) {
    if (!id) return NULL;
    for (guint i = 0; i < g_apps->len; i++) {
        CoconFav *a = g_apps->pdata[i];
        if (!strcmp(a->id, id)) return a;
    }
    return NULL;
}

static gboolean favorites_has(const char *id) {
    GPtrArray *ids = favorites_read_ids();
    gboolean found = FALSE;
    if (!ids) {
        for (int i = 0; DEFAULT_FAVS[i]; i++)
            if (!strcmp(DEFAULT_FAVS[i], id)) { found = TRUE; break; }
    } else {
        for (guint i = 0; i < ids->len; i++)
            if (!strcmp(ids->pdata[i], id)) { found = TRUE; break; }
        g_ptr_array_free(ids, TRUE);
    }
    return found;
}

/* Add/remove rewrite the whole file (tiny). The GFileMonitor picks the
 * change back up and rebuilds — here and in a running dash. */
static void favorites_add(const char *id) {
    if (!id || favorites_has(id)) return;
    GPtrArray *ids = favorites_read_ids();
    if (!ids) {
        ids = g_ptr_array_new_with_free_func(g_free);
        for (int i = 0; DEFAULT_FAVS[i]; i++)
            g_ptr_array_add(ids, g_strdup(DEFAULT_FAVS[i]));
    }
    g_ptr_array_add(ids, g_strdup(id));
    favorites_write_ids(ids);
    g_ptr_array_free(ids, TRUE);
}

static void favorites_remove(const char *id) {
    GPtrArray *ids = favorites_read_ids();
    if (!ids) {
        ids = g_ptr_array_new_with_free_func(g_free);
        for (int i = 0; DEFAULT_FAVS[i]; i++)
            if (strcmp(DEFAULT_FAVS[i], id))
                g_ptr_array_add(ids, g_strdup(DEFAULT_FAVS[i]));
    } else {
        for (guint i = 0; i < ids->len; ) {
            if (!strcmp(ids->pdata[i], id))
                g_ptr_array_remove_index(ids, i);
            else
                i++;
        }
    }
    favorites_write_ids(ids);
    g_ptr_array_free(ids, TRUE);
}

/* ---------- icon size: --size > env > dock.conf > 48 ---------- */

static int clamp_size(int s) {
    return CLAMP(s, SIZE_MIN, SIZE_MAX);
}

static int config_load_size(void) {
    const char *env = getenv("COCON_DOCK_SIZE");
    if (env && env[0]) return clamp_size(atoi(env));
    char *p = conf_path();
    GKeyFile *kf = g_key_file_new();
    int size = SIZE_DEFAULT;
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
        GError *err = NULL;
        int v = g_key_file_get_integer(kf, "dock", "size", &err);
        if (!err) size = clamp_size(v);
        g_clear_error(&err);
    }
    g_key_file_free(kf);
    g_free(p);
    return size;
}

/* [dock] enabled=false: the user turned the dock off in cocon-prefs,
 * the autostarted daemon exits at once. Default on. */
static gboolean config_load_enabled(void) {
    char *p = conf_path();
    GKeyFile *kf = g_key_file_new();
    gboolean on = TRUE;
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)) {
        GError *err = NULL;
        gboolean v = g_key_file_get_boolean(kf, "dock", "enabled", &err);
        if (!err) on = v;
        g_clear_error(&err);
    }
    g_key_file_free(kf);
    g_free(p);
    return on;
}

/* panel.conf [panel]: bottom position and height (same defaults as
 * cocon-panel), so the dock can sit above a bottom panel instead of
 * covering it. */
static void panel_bottom_read(gboolean *bottom, int *height) {
    *bottom = FALSE;
    *height = PANEL_HEIGHT_DEFAULT;
    char *path = g_build_filename(g_get_user_config_dir(), "cocon", "panel.conf", NULL);
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
        g_key_file_load_from_file(kf, "/etc/xdg/cocon/panel.conf", G_KEY_FILE_NONE, NULL);
    g_free(path);
    GError *e = NULL;
    gboolean b = g_key_file_get_boolean(kf, "panel", "bottom", &e);
    if (e) g_error_free(e); else *bottom = b;
    e = NULL;
    int h = g_key_file_get_integer(kf, "panel", "height", &e);
    if (e) g_error_free(e);
    else *height = CLAMP(h, PANEL_HEIGHT_MIN, PANEL_HEIGHT_MAX);
    g_key_file_free(kf);
}

/* ---------- apps ---------- */

static void fav_free(CoconFav *a) {
    if (!a) return;
    g_clear_object(&a->info);
    g_clear_object(&a->icon);
    if (a->btn) g_object_unref(a->btn);
    g_free(a->id); g_free(a->name); g_free(a->comment);
    g_free(a);
}

static void load_apps(void) {
    g_apps = g_ptr_array_new_with_free_func((GDestroyNotify)fav_free);
    g_order = g_ptr_array_new(); /* borrows from g_apps */
    GList *all = g_app_info_get_all(), *l;
    for (l = all; l; l = l->next) {
        GAppInfo *info = l->data;
        if (!G_IS_DESKTOP_APP_INFO(info)) { g_object_unref(info); continue; }
        GDesktopAppInfo *dinfo = G_DESKTOP_APP_INFO(info);
        if (g_desktop_app_info_get_nodisplay(dinfo)) { g_object_unref(info); continue; }
        if (!g_app_info_should_show(info)) { g_object_unref(info); continue; }
        const char *id = g_app_info_get_id(info);
        if (!id) { g_object_unref(info); continue; }
        CoconFav *a = g_new0(CoconFav, 1);
        a->info = info;
        a->id = g_strdup(id);
        a->name = g_strdup(g_app_info_get_name(info));
        const char *c = g_app_info_get_description(info);
        a->comment = g_strdup(c ? c : "");
        a->icon = g_app_info_get_icon(info);
        if (a->icon) g_object_ref(a->icon);
        g_ptr_array_add(g_apps, a);
    }
    g_list_free(all);
}

static void sync_order(void) {
    g_ptr_array_set_size(g_order, 0);
    GPtrArray *ids = favorites_read_ids();
    if (!ids) {
        for (int i = 0; DEFAULT_FAVS[i]; i++) {
            CoconFav *a = find_app(DEFAULT_FAVS[i]);
            if (a) g_ptr_array_add(g_order, a);
        }
    } else {
        for (guint i = 0; i < ids->len; i++) {
            CoconFav *a = find_app(ids->pdata[i]);
            if (a) g_ptr_array_add(g_order, a);
        }
        g_ptr_array_free(ids, TRUE);
    }
}

/* ---------- icons ---------- */

/* Normalize any pixbuf to size x size: keep-ratio scale + center on a
 * transparent canvas (same recipe as cocon-dash, parameterized). */
static GdkPixbuf *icon_normalized(GdkPixbuf *src, int size) {
    if (!src || size < 1) return NULL;
    int w = gdk_pixbuf_get_width(src), h = gdk_pixbuf_get_height(src);
    if (w <= 0 || h <= 0) return NULL;
    double s = (double)size / (w > h ? w : h);
    int nw = MAX(1, (int)(w * s + 0.5)), nh = MAX(1, (int)(h * s + 0.5));
    GdkPixbuf *dst = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, size, size);
    gdk_pixbuf_fill(dst, 0x00000000);
    GdkPixbuf *sc = (nw == w && nh == h) ? g_object_ref(src)
        : gdk_pixbuf_scale_simple(src, nw, nh, GDK_INTERP_BILINEAR);
    if (sc) {
        gdk_pixbuf_copy_area(sc, 0, 0, nw, nh, dst,
            (size - nw) / 2, (size - nh) / 2);
        g_object_unref(sc);
    }
    return dst;
}

/* ---------- launching ---------- */

/* `tazbox su CMD` entries (spk-gui, trame-gui...) run through cocon-su
 * when installed (doas, the admin's own password). TRUE when handled
 * here, *err set if the spawn failed. */
static gboolean launch_su(GAppInfo *info, GError **err) {
    const char *cl = g_app_info_get_commandline(info);
    char *su = cl && g_str_has_prefix(cl, "tazbox su ")
        ? g_find_program_in_path("cocon-su") : NULL;
    if (!su)
        return FALSE;
    char **argv = NULL;
    if (g_shell_parse_argv(cl + 10, NULL, &argv, err)) {
        GPtrArray *a = g_ptr_array_new();
        g_ptr_array_add(a, su);
        for (int i = 0; argv[i]; i++)
            if (argv[i][0] != '%')      /* no file to pass: drop field codes */
                g_ptr_array_add(a, argv[i]);
        g_ptr_array_add(a, NULL);
        g_spawn_async(NULL, (char **)a->pdata, NULL, 0, NULL, NULL, NULL, err);
        g_ptr_array_free(a, TRUE);
    }
    g_strfreev(argv);
    g_free(su);
    return TRUE;
}

static void launch_fav(CoconFav *a) {
    GError *err = NULL;
    if (launch_su(a->info, &err)) {
        if (err) {
            g_warning("cocon-dock: failed to launch '%s': %s", a->name, err->message);
            g_clear_error(&err);
        }
        return;
    }
    GdkAppLaunchContext *ctx = gdk_display_get_app_launch_context(
        gtk_widget_get_display(g_win));
    if (!g_app_info_launch(a->info, NULL, G_APP_LAUNCH_CONTEXT(ctx), &err)) {
        g_warning("cocon-dock: failed to launch '%s': %s", a->name,
            err ? err->message : "?");
        g_clear_error(&err);
    }
    g_object_unref(ctx);
    /* Overlay stays: the autohide loop hides it once the window maps. */
}

static void on_btn_clicked(GtkButton *b, gpointer u) {
    (void)b;
    /* Clicking is an explicit interaction: bridge the launch flicker only.
     * g_pending_hide hides the bar as soon as the window maps (see poll);
     * hovering the bar extends via the zone refresh anyway. */
    g_hold_until = g_get_monotonic_time() + (gint64)CLICK_HOLD_MS * 1000;
    g_pending_hide = TRUE;
    launch_fav((CoconFav *)u);
}

/* Menu dismissed (item picked or click elsewhere): drop it and, in daemon
 * mode, hide the bar now if the pointer is away and the poll would only
 * wait for the hold to expire. */
static void menu_done(GtkMenuShell *menu, gpointer u) {
    (void)u;
    g_menu_open = FALSE;
    gtk_widget_destroy(GTK_WIDGET(menu));
    if (g_daemon && g_shown && g_hold_until > g_get_monotonic_time()
        && !pointer_in_zone()) {
        g_hold_until = 0;
        dock_hide();
    }
}

/* Right-click a dock icon: remove it from favorites. */
static gboolean on_btn_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    if (e->type != GDK_BUTTON_PRESS || e->button != 3) return FALSE;
    CoconFav *a = (CoconFav *)u;
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *prefs = gtk_menu_item_new_with_label(_("Preferences"));
    g_signal_connect_swapped(prefs, "activate", G_CALLBACK(prefs_show), NULL);
    gtk_container_add(GTK_CONTAINER(menu), prefs);
    gtk_container_add(GTK_CONTAINER(menu), gtk_separator_menu_item_new());
    char *label = g_strdup_printf(_("Remove '%s' from favorites"), a->name);
    GtkWidget *item = gtk_menu_item_new_with_label(label);
    g_free(label);
    g_signal_connect_swapped(item, "activate",
        G_CALLBACK(favorites_remove), a->id);
    gtk_container_add(GTK_CONTAINER(menu), item);
    gtk_widget_show_all(menu);
    /* One-shot menu: destroy it once dismissed (chosen or cancelled).
     * While it is open, an outside press belongs to the menu and must
     * not trigger the click-to-hide watch. */
    g_menu_open = TRUE;
    g_signal_connect(menu, "selection-done", G_CALLBACK(menu_done), NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)e);
    return TRUE;
}

/* Raw icon pixels at ~size px (caller frees, may be NULL). */
static GdkPixbuf *raw_icon_at(CoconFav *a, int size) {
    GdkPixbuf *raw = NULL;
    GtkIconTheme *th = gtk_icon_theme_get_default();
    if (a->icon) {
        if (G_IS_THEMED_ICON(a->icon)) {
            const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(a->icon));
            GtkIconInfo *ii = names ? gtk_icon_theme_choose_icon(th,
                (const char **)names, size, 0) : NULL;
            if (ii) { raw = gtk_icon_info_load_icon(ii, NULL); g_object_unref(ii); }
        } else if (G_IS_FILE_ICON(a->icon)) {
            GFile *f = g_file_icon_get_file(G_FILE_ICON(a->icon));
            char *p = g_file_get_path(f);
            if (p) { raw = gdk_pixbuf_new_from_file(p, NULL); g_free(p); }
        }
    }
    if (!raw)
        raw = gtk_icon_theme_load_icon(th, "application-x-executable",
            size, 0, NULL);
    return raw;
}
static GtkWidget *make_btn(CoconFav *a) {
    GtkWidget *btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    int pad = 6;
    gtk_widget_set_size_request(btn, g_icon_size + pad * 2, g_icon_size + pad * 2);
    GtkWidget *img = gtk_image_new();
    gtk_widget_set_size_request(img, g_icon_size, g_icon_size);
    GdkPixbuf *raw = raw_icon_at(a, g_icon_size);
    GdkPixbuf *norm = icon_normalized(raw, g_icon_size);
    if (norm) {
        gtk_image_set_from_pixbuf(GTK_IMAGE(img), norm);
        g_object_unref(norm);
    } else {
        gtk_image_set_from_icon_name(GTK_IMAGE(img),
            "application-x-executable", GTK_ICON_SIZE_DIALOG);
        gtk_image_set_pixel_size(GTK_IMAGE(img), g_icon_size);
    }
    if (raw) g_object_unref(raw);
    gtk_container_add(GTK_CONTAINER(btn), img);
    char *tip = a->comment[0] ? g_strdup_printf("%s\n%s", a->name, a->comment)
                              : g_strdup(a->name);
    gtk_widget_set_tooltip_text(btn, tip);
    g_free(tip);
    gtk_widget_set_can_focus(btn, FALSE);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_btn_clicked), a);
    g_signal_connect(btn, "button-press-event", G_CALLBACK(on_btn_press), a);
    return btn;
}

/* Rebuild the bar from g_order (off-cycle: never from size-allocate). */
static void rebuild_dock(void) {
    if (!g_box) return;
    sync_order();
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_box));
    for (GList *l = kids; l; l = l->next)
        gtk_container_remove(GTK_CONTAINER(g_box), GTK_WIDGET(l->data));
    g_list_free(kids);
    for (guint i = 0; i < g_apps->len; i++) {
        CoconFav *a = g_apps->pdata[i];
        if (a->btn) { g_object_unref(a->btn); a->btn = NULL; }
    }
    for (guint i = 0; i < g_order->len; i++) {
        CoconFav *a = g_order->pdata[i];
        a->btn = make_btn(a);
        g_object_ref_sink(a->btn);
        gtk_container_add(GTK_CONTAINER(g_box), a->btn);
    }
    gtk_widget_show_all(g_box);
    dock_position();
}

/* ---------- show / hide / position ---------- */

static int dock_y(const GdkRectangle *geo, int dock_h, int panel_h,
                  gboolean bottom) {
    int y = geo->y + geo->height - dock_h - DOCK_GAP;
    return bottom ? y - panel_h : y;
}

static void dock_position(void) {
    if (!g_win) return;
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = d ? gdk_display_get_primary_monitor(d) : NULL;
    GdkRectangle g = { 0, 0, 800, 600 };
    if (m) gdk_monitor_get_geometry(m, &g);
    gint w = 0, h = 0;
    if (g_box) {
        /* Preferred size already includes the box border: use as-is. */
        GtkRequisition req;
        gtk_widget_get_preferred_size(g_box, &req, NULL);
        w = req.width;
        h = req.height;
    }
    if (w < 10) { /* fallback estimate before first allocation */
        int n = (int)(g_order ? g_order->len : 0);
        w = n * (g_icon_size + 18) + 24;
        h = g_icon_size + 28;
    }
    gtk_window_move(GTK_WINDOW(g_win), g.x + (g.width - w) / 2,
        dock_y(&g, h, g_panel_h, g_panel_bottom));
}

static void dock_show(void) {
    if (!g_win) return;
    if (gtk_widget_is_visible(g_win) && !mapped_in_x())
        gtk_widget_hide(g_win); /* GTK is out of sync: hide, then map again */
    if (!gtk_widget_is_visible(g_win)) {
        gtk_widget_show_all(g_win);
        gtk_window_present(GTK_WINDOW(g_win));
        /* Sticky is set at build time but lost across a WM remap. */
        gtk_window_stick(GTK_WINDOW(g_win));
    }
    dock_position();
    g_shown = TRUE;
}

static void dock_hide(void) {
    if (g_win && gtk_widget_is_visible(g_win))
        gtk_widget_hide(g_win);
    g_shown = FALSE;
}

static void dock_toggle(void) {
    if (g_win && gtk_widget_is_visible(g_win)) dock_hide();
    else dock_show();
}

static void dock_position_cb(GtkWidget *w, GdkRectangle *a, gpointer u) {
    (void)w; (void)a; (void)u;
    if (gtk_widget_is_visible(g_win)) {
        dock_position();
        dock_shape();
    }
}

#define CORNER_R 16

/* Rounded shape mask (XShape): real rounded corners without a compositor.
 * Stock SliTaz runs no xcompmgr, so CSS border-radius alone leaves black
 * corners (opaque window background). Reapplied on every allocate. */
static void dock_shape(void) {
    if (!g_win || !gtk_widget_get_realized(g_win)) return;
    GtkAllocation a;
    gtk_widget_get_allocation(g_win, &a);
    int w = a.width, h = a.height, r = CORNER_R;
    if (w < 2 * r || h < 2 * r || h > 256) return;
    /* One rect per row, narrowed in the corner bands (circle equation).
     * Crisp 1px steps, no antialiasing: exact under XShape. */
    cairo_rectangle_int_t rects[256];
    for (int y = 0; y < h; y++) {
        int inset = 0;
        if (y < r) {
            double dy = r - y - 0.5;
            inset = (int)ceil(r - sqrt((double)r * r - dy * dy));
        } else if (y >= h - r) {
            double dy = y - (h - r) + 0.5;
            inset = (int)ceil(r - sqrt((double)r * r - dy * dy));
        }
        rects[y].x = inset;
        rects[y].y = y;
        rects[y].width = w - 2 * inset;
        rects[y].height = 1;
    }
    cairo_region_t *reg = cairo_region_create_rectangles(rects, h);
    if (dbg()) g_printerr("cocon-dock-debug: shape %dx%d -> %d rects\n",
        w, h, reg ? cairo_region_num_rectangles(reg) : -1);
    if (reg) {
        gtk_widget_shape_combine_region(g_win, reg);
        cairo_region_destroy(reg);
    }
}

/* ---------- EWMH autohide (pure Xlib, no wnck) ---------- */

static Atom xa(const char *name) {
    return XInternAtom(g_xdpy, name, False);
}

/* Own dock XID, to never count itself. 0 if unknown. */
static Window self_xid(void) {
    if (!g_win || !gtk_widget_get_realized(g_win)) return 0;
    GdkWindow *gw = gtk_widget_get_window(g_win);
    return gw ? (Window)gdk_x11_window_get_xid(gw) : 0;
}

/* X truth about our own window: the WM can unmap us behind GTK's back
 * (desktop switch, WM restart) and GTK then still believes the bar is up,
 * so it never remaps it and the dock is gone for good. */
static gboolean mapped_in_x(void) {
    Window w = self_xid();
    XWindowAttributes at;
    if (!g_xdpy || !w) return TRUE;
    if (!XGetWindowAttributes(g_xdpy, w, &at)) return TRUE;
    return at.map_state == IsViewable;
}

static unsigned long cur_desktop(void) {
    Atom prop = xa("_NET_CURRENT_DESKTOP");
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_xdpy, DefaultRootWindow(g_xdpy), prop,
            0, 1, False, XA_CARDINAL, &actual, &fmt, &n, &extra,
            &data) == Success && data) {
        unsigned long d = (n > 0) ? *(unsigned long *)data : 0;
        XFree(data);
        return d;
    }
    return 0;
}

/* TRUE if w carries the given _NET_WM_STATE atom. */
static gboolean window_has_state(Window w, const char *state_name) {
    Atom prop = xa("_NET_WM_STATE");
    Atom want = xa(state_name);
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    gboolean found = FALSE;
    if (XGetWindowProperty(g_xdpy, w, prop, 0, 32, False, XA_ATOM,
            &actual, &fmt, &n, &extra, &data) == Success && data) {
        Atom *atoms = (Atom *)data;
        for (unsigned long i = 0; i < n; i++) {
            if (atoms[i] == want) { found = TRUE; break; }
        }
        XFree(data);
    }
    return found;
}

static gboolean window_is_hidden(Window w) {
    return window_has_state(w, "_NET_WM_STATE_HIDDEN") ||
           window_has_state(w, "_NET_WM_STATE_SKIP_TASKBAR");
}

/* TRUE unless the type is explicitly dock/panel/desktop/notification. */
static gboolean window_is_normal(Window w) {
    Atom prop = xa("_NET_WM_WINDOW_TYPE");
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_xdpy, w, prop, 0, 32, False, XA_ATOM,
            &actual, &fmt, &n, &extra, &data) != Success || !data)
        return TRUE; /* no type: plain old X window, counts */
    Atom *atoms = (Atom *)data;
    Atom normal = xa("_NET_WM_WINDOW_TYPE_NORMAL");
    Atom dialog = xa("_NET_WM_WINDOW_TYPE_DIALOG");
    gboolean ok = FALSE;
    for (unsigned long i = 0; i < n; i++) {
        if (atoms[i] == normal || atoms[i] == dialog) { ok = TRUE; break; }
    }
    XFree(data);
    return ok;
}

static unsigned long window_desktop(Window w, unsigned long cur) {
    Atom prop = xa("_NET_WM_DESKTOP");
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_xdpy, w, prop, 0, 1, False, XA_CARDINAL,
            &actual, &fmt, &n, &extra, &data) == Success && data) {
        unsigned long d = (n > 0) ? *(unsigned long *)data : cur;
        XFree(data);
        return d;
    }
    return cur; /* sticky / unspecified: counts on every desktop */
}

/* Any mapped normal window on the current desktop (excluding ourselves)? */
static gboolean has_window_on_current(void) {
    if (!g_xdpy) return FALSE;
    Atom prop = xa("_NET_CLIENT_LIST");
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_xdpy, DefaultRootWindow(g_xdpy), prop,
            0, 1024, False, XA_WINDOW, &actual, &fmt, &n, &extra,
            &data) != Success || !data)
        return FALSE;
    Window *wins = (Window *)data;
    Window self = self_xid();
    unsigned long cur = cur_desktop();
    gboolean found = FALSE;
    for (unsigned long i = 0; i < n && !found; i++) {
        if (wins[i] == self || wins[i] == 0) continue;
        XWindowAttributes at = { 0 };
        if (!XGetWindowAttributes(g_xdpy, wins[i], &at)) continue;
        if (at.map_state != IsViewable) continue;
        unsigned long d = window_desktop(wins[i], cur);
        if (d != cur && d != 0xFFFFFFFFUL) continue;
        if (window_is_hidden(wins[i])) continue;
        if (!window_is_normal(wins[i])) continue;
        found = TRUE;
    }
    XFree(data);
    return found;
}

/* Primary monitor geometry: the dock lives there, and so does the
 * bottom-edge reveal. */
static GdkRectangle monitor_geometry(void) {
    GdkRectangle g = { 0, 0, 800, 600 };
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = d ? gdk_display_get_primary_monitor(d) : NULL;
    if (m) gdk_monitor_get_geometry(m, &g);
    return g;
}

/* Does the rect (x, y, w, h) cover the whole monitor area? */
static gboolean rect_covers(int x, int y, int w, int h, const GdkRectangle *m) {
    return x <= m->x && y <= m->y &&
           x + w >= m->x + m->width && y + h >= m->y + m->height;
}

/* Fullscreen decision from the EWMH state and geometry: the EWMH state
 * wins, a maximized window is never fullscreen, and a borderless window
 * sized over the whole monitor is (games and some players never set the
 * EWMH state). */
static gboolean fullscreen_from_state(gboolean ewmh, gboolean max_horz,
        gboolean max_vert, gboolean covers) {
    if (ewmh) return TRUE;
    if (max_horz || max_vert) return FALSE;
    return covers;
}

static gboolean window_is_fullscreen(Window w, XWindowAttributes *at) {
    gboolean ewmh = window_has_state(w, "_NET_WM_STATE_FULLSCREEN");
    gboolean max_horz = FALSE, max_vert = FALSE, covers = FALSE;
    if (!ewmh) {
        max_horz = window_has_state(w, "_NET_WM_STATE_MAXIMIZED_HORZ");
        max_vert = window_has_state(w, "_NET_WM_STATE_MAXIMIZED_VERT");
        if (!max_horz && !max_vert) {
            GdkRectangle m = monitor_geometry();
            Window child = 0;
            int x = 0, y = 0;
            if (XTranslateCoordinates(g_xdpy, w, DefaultRootWindow(g_xdpy),
                    0, 0, &x, &y, &child))
                covers = rect_covers(x, y, at->width, at->height, &m);
        }
    }
    return fullscreen_from_state(ewmh, max_horz, max_vert, covers);
}

/* Fullscreen window on the current desktop? The dock stays off then:
 * revealing above a fullscreen app makes no sense. The EWMH state counts
 * whatever monitor the window is on; the geometry fallback only looks at
 * the primary monitor, where the dock lives. Skip-taskbar windows count
 * here: fullscreen games and the dash set it. */
static gboolean has_fullscreen_on_current(void) {
    if (!g_xdpy) return FALSE;
    Atom prop = xa("_NET_CLIENT_LIST");
    Atom actual = None;
    int fmt = 0;
    unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_xdpy, DefaultRootWindow(g_xdpy), prop,
            0, 1024, False, XA_WINDOW, &actual, &fmt, &n, &extra,
            &data) != Success || !data)
        return FALSE;
    Window *wins = (Window *)data;
    Window self = self_xid();
    unsigned long cur = cur_desktop();
    gboolean found = FALSE;
    for (unsigned long i = 0; i < n && !found; i++) {
        if (wins[i] == self || wins[i] == 0) continue;
        XWindowAttributes at = { 0 };
        if (!XGetWindowAttributes(g_xdpy, wins[i], &at)) continue;
        if (at.map_state != IsViewable) continue;
        unsigned long d = window_desktop(wins[i], cur);
        if (d != cur && d != 0xFFFFFFFFUL) continue;
        if (window_has_state(wins[i], "_NET_WM_STATE_HIDDEN")) continue;
        if (!window_is_normal(wins[i])) continue;
        if (window_is_fullscreen(wins[i], &at))
            found = TRUE;
    }
    XFree(data);
    return found;
}

/* Root pointer coordinates, FALSE on failure. */
static gboolean pointer_xy(int *x, int *y) {
    if (!g_xdpy) return FALSE;
    Window root = DefaultRootWindow(g_xdpy), child = 0;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    if (!XQueryPointer(g_xdpy, root, &root, &child, &rx, &ry, &wx, &wy,
            &mask))
        return FALSE;
    *x = rx;
    *y = ry;
    return TRUE;
}

/* Pointer height (root Y) on the primary monitor, -1 on failure. */
static int pointer_y(void) {
    int x = 0, y = 0;
    return pointer_xy(&x, &y) ? y : -1;
}

static int monitor_bottom(void) {
    GdkRectangle g = monitor_geometry();
    return g.y + g.height;
}

/* Pointer touching the bottom edge of the primary monitor? */
static gboolean pointer_at_bottom(void) {
    int ry = pointer_y();
    return ry >= 0 && ry >= monitor_bottom() - EDGE_PX;
}

/* Hold zone measured from the screen bottom, extended by the bottom panel
 * height: the dock sits above the panel, pointer moves through it to the bar. */
static int dock_zone_top(int screen_bottom, int panel_h, gboolean bottom) {
    return screen_bottom - HOLD_PX - (bottom ? panel_h : 0);
}

/* Pointer inside the dock zone (bar + approach margin)? */
static gboolean pointer_in_zone(void) {
    int ry = pointer_y();
    return ry >= 0 && ry >= dock_zone_top(monitor_bottom(), g_panel_h,
                                         g_panel_bottom);
}

/* Is the root point (x, y) inside the bar window? */
static gboolean point_in_rect(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static gboolean click_in_dock(int x, int y) {
    Window w = self_xid();
    XWindowAttributes at;
    Window child = 0;
    int ox = 0, oy = 0;
    if (!g_xdpy || !w) return FALSE;
    if (!XGetWindowAttributes(g_xdpy, w, &at)) return FALSE;
    if (!XTranslateCoordinates(g_xdpy, w, DefaultRootWindow(g_xdpy), 0, 0,
            &ox, &oy, &child))
        return FALSE;
    return point_in_rect(x, y, ox, oy, at.width, at.height);
}

/* Raw pointer events on the display, through XInput2: a click outside the
 * bar hides it at once, and the app still receives the click (no grab, no
 * event replay). A press and release far apart is a drag (a file onto the
 * bar, text selection), never a dismissal. An X server without XI2 keeps
 * the timeout-only dismissal. */
static int xi_ignore_error(Display *dpy, XErrorEvent *ev) {
    (void)dpy; (void)ev;
    return 0;
}

static void click_watch_drain(void);

/* Process a raw press/release as soon as it arrives: the pointer is still
 * where the click happened, which a 200 ms poll cannot promise. */
static gboolean click_io_cb(GIOChannel *ch, GIOCondition cond, gpointer data) {
    (void)ch; (void)data;
    if (cond & (G_IO_HUP | G_IO_ERR))
        return G_SOURCE_REMOVE;
    click_watch_drain();
    return G_SOURCE_CONTINUE;
}

static void click_watch_start(void) {
    int ev = 0, err = 0;
    if (!g_xdpy) return;
    if (!XQueryExtension(g_xdpy, "XInputExtension", &g_xi_opcode, &ev, &err)) {
        g_xi_opcode = -1;
        return;
    }
    /* An XInput 1.x server answers XIQueryVersion with BadRequest: catch
     * it here, the process default handler would end the dock. */
    XErrorHandler old = XSetErrorHandler(xi_ignore_error);
    int major = 2, minor = 0;
    Status query = XIQueryVersion(g_xdpy, &major, &minor);
    Status select = BadRequest;
    if (query == Success) {
        unsigned char bits[XIMaskLen(XI_LASTEVENT)] = { 0 };
        XISetMask(bits, XI_RawButtonPress);
        XISetMask(bits, XI_RawButtonRelease);
        XISetMask(bits, XI_RawMotion);
        /* XIAllDevices, not XIAllMasterDevices: this X server emits the
         * master's raw press but not its raw release, so a master-only
         * selection never sees the end of a click. Slave+master presses
         * just overwrite the pending press; the slave release dismisses. */
        XIEventMask mask = { XIAllDevices, sizeof(bits), bits };
        select = XISelectEvents(g_xdpy, DefaultRootWindow(g_xdpy), &mask, 1);
        if (dbg())
            g_printerr("cocon-dock-debug: xi mask len=%d press=%d release=%d "
                "select=%d\n", (int)sizeof(bits), XI_RawButtonPress,
                XI_RawButtonRelease, select);
    }
    XSync(g_xdpy, False);
    XSetErrorHandler(old);
    if (query != Success || select != Success) {
        g_xi_opcode = -1;
        if (dbg())
            g_printerr("cocon-dock-debug: XInput2 raw events unavailable\n");
        return;
    }
    GIOChannel *ch = g_io_channel_unix_new(ConnectionNumber(g_xdpy));
    g_io_add_watch(ch, G_IO_IN | G_IO_HUP | G_IO_ERR, click_io_cb, NULL);
    g_io_channel_unref(ch);
}

static void click_watch_drain(void) {
    if (!g_xdpy || g_xi_opcode < 0) return;
    while (XPending(g_xdpy)) {
        XEvent ev;
        XNextEvent(g_xdpy, &ev);
        if (ev.type != GenericEvent || ev.xcookie.extension != g_xi_opcode)
            continue;
        XGenericEventCookie *c = &ev.xcookie;
        if (!XGetEventData(g_xdpy, c))
            continue;
        XIRawEvent *re = c->data;
        if (dbg() && (c->evtype == XI_RawButtonPress ||
                c->evtype == XI_RawButtonRelease))
            g_printerr("cocon-dock-debug: raw %s detail=%d shown=%d\n",
                c->evtype == XI_RawButtonPress ? "press" : "release",
                re->detail, g_shown);
        if (c->evtype == XI_RawMotion) {
            /* Raw motion carries the absolute pointer position, raw button
             * events carry none: keep the last one for press/release. */
            XIValuatorState *v = &re->valuators;
            if (v->mask && v->mask_len >= 1 && XIMaskIsSet(v->mask, 0)
                && XIMaskIsSet(v->mask, 1)) {
                g_ptr_x = (int)(v->values[0] + 0.5);
                g_ptr_y = (int)(v->values[1] + 0.5);
                g_ptr_known = TRUE;
            }
        } else if (c->evtype == XI_RawButtonPress && g_shown
                   && g_hold_until > 0 && !g_menu_open
                   && re->detail >= 1 && re->detail <= 3) {
            int x = g_ptr_x, y = g_ptr_y;
            gboolean has = g_ptr_known || pointer_xy(&x, &y);
            if (has && !click_in_dock(x, y)) {
                g_press_valid = TRUE;
                g_press_x = x;
                g_press_y = y;
                g_press_time = g_get_monotonic_time();
                g_press_button = re->detail;
            }
        } else if (c->evtype == XI_RawButtonRelease && g_press_valid
                   && (guint)re->detail == g_press_button) {
            int x = g_ptr_x, y = g_ptr_y;
            gboolean has = g_ptr_known || pointer_xy(&x, &y);
            g_press_valid = FALSE;
            if (has
                && abs(x - g_press_x) <= CLICK_MOVE_PX
                && abs(y - g_press_y) <= CLICK_MOVE_PX
                && !click_in_dock(x, y)) {
                if (dbg())
                    g_printerr("cocon-dock-debug: click outside at %d,%d, hide\n",
                        x, y);
                g_hold_until = 0;
                dock_hide();
            }
        }
        XFreeEventData(g_xdpy, c);
    }
}

static gboolean poll_cb(gpointer u) {
    (void)u;
    if (!g_daemon) return G_SOURCE_CONTINUE;
    click_watch_drain();
    gint64 now = g_get_monotonic_time();
    if (g_press_valid && now - g_press_time > (gint64)2 * G_USEC_PER_SEC)
        g_press_valid = FALSE; /* lost release: a grab or a crash */
    if (g_menu_open) {
        /* Keep the bar up while a dock menu is open: the menu can reach
         * above the hold zone, and its own dismissal decides the hide. */
        g_hold_until = now + (gint64)HOLD_MS * 1000;
        return G_SOURCE_CONTINUE;
    }
    gboolean full = has_fullscreen_on_current();
    gboolean busy = has_window_on_current();
    if (dbg())
        g_printerr("cocon-dock-debug: busy=%d full=%d shown=%d size=%d n=%u "
            "menu=%d y=%d hold=%d\n",
            busy, full, g_shown, g_icon_size, g_order ? g_order->len : 0,
            g_menu_open, pointer_y(), g_hold_until > now);
    if (full) {
        /* Fullscreen app: the dock stays off, no edge reveal. Checked
         * before "empty desktop": a lone fullscreen window with
         * skip-taskbar must not make the bar always visible. */
        g_hold_until = 0;
        if (g_shown) dock_hide();
    } else if (!busy) {
        /* Empty desktop: always visible, hold irrelevant. */
        g_hold_until = 0;
        if (!g_shown || !mapped_in_x()) dock_show();
        else dock_position(); /* keep centered under layout changes */
    } else if (g_pending_hide && !pointer_in_zone()) {
        /* Launched window mapped while the pointer left for it:
         * hide promptly instead of lingering on the click hold. */
        g_pending_hide = FALSE;
        g_hold_until = 0;
        if (g_shown) dock_hide();
    } else if (pointer_at_bottom() || (g_shown && pointer_in_zone())) {
        /* Only the bottom edge reveals; the zone just holds a visible
         * dock, so the user can move up and click an icon. Working low
         * on the screen no longer pops it up. */
        g_hold_until = now + (gint64)HOLD_MS * 1000;
        if (!g_shown || !mapped_in_x()) dock_show();
    } else if (g_shown && now < g_hold_until) {
        /* Grace period: still visible after the pointer left the zone.
         * Hides on click-elsewhere (pointer far) once expired, or as soon
         * as the launched window maps (busy stays, zone empty). */
    } else {
        g_hold_until = 0;
        g_pending_hide = FALSE;
        if (g_shown) dock_hide();
    }
    return G_SOURCE_CONTINUE;
}

/* ---------- drag and drop: .desktop files / desktop-ids ---------- */

static void on_data_received(GtkWidget *w, GdkDragContext *ctx,
        gint x, gint y, GtkSelectionData *sel, guint info, guint time,
        gpointer u) {
    (void)w; (void)x; (void)y; (void)info; (void)u;
    if (!sel || gtk_selection_data_get_length(sel) <= 0) {
        gtk_drag_finish(ctx, FALSE, FALSE, time);
        return;
    }
    gboolean ok = FALSE;
    if (gtk_selection_data_targets_include_uri(sel)) {
        char **uris = gtk_selection_data_get_uris(sel);
        for (int i = 0; uris && uris[i]; i++) {
            char *path = g_filename_from_uri(uris[i], NULL, NULL);
            if (!path) continue;
            char *base = g_path_get_basename(path);
            g_free(path);
            if (g_str_has_suffix(base, ".desktop") && find_app(base)) {
                favorites_add(base);
                ok = TRUE;
            }
            g_free(base);
        }
        g_strfreev(uris);
    } else {
        char *txt = (char *)gtk_selection_data_get_text(sel);
        if (!txt)
            txt = g_strndup((char *)gtk_selection_data_get_data(sel),
                gtk_selection_data_get_length(sel));
        if (txt) {
            g_strstrip(txt);
            char *base = g_path_get_basename(txt);
            g_free(txt);
            if (g_str_has_suffix(base, ".desktop") && find_app(base)) {
                favorites_add(base);
                ok = TRUE;
            }
            g_free(base);
        }
    }
    gtk_drag_finish(ctx, ok, FALSE, time);
}

/* ---------- daemon and preferences ---------- */

/* Autohide loop; the instance stays alive without any window shown. */
static guint g_poll_id = 0;
static gboolean g_held = FALSE;

static void daemon_start(void) {
    g_daemon = TRUE;
    if (!g_xdpy) {
        g_xdpy = XOpenDisplay(NULL);
        if (!g_xdpy)
            g_warning("cocon-dock: cannot open X display, no autohide");
        else
            click_watch_start();
    }
    if (!g_poll_id)
        g_poll_id = g_timeout_add(POLL_MS, poll_cb, NULL);
    if (!g_held) {
        g_application_hold(G_APPLICATION(g_app));
        g_held = TRUE;
    }
}

/* The dock settings (on/off, icon size, favorites) live in cocon-prefs,
 * page Dock: one editor for the dock and the dash favorites. */
static void prefs_show(void) {
    GError *e = NULL;
    if (!g_spawn_command_line_async("cocon-prefs dock", &e)) {
        g_printerr("cocon-dock: cocon-prefs: %s\n", e->message);
        g_error_free(e);
    }
    if (!g_daemon)
        g_application_quit(G_APPLICATION(g_app));
}

/* ---------- UI construction ---------- */

/* Dock colors follow the GTK theme: cocon-ctrl's dark/light switch only
 * changes gtk-theme-name (xsettings). SliTaz themes name their colors
 * bg_color/fg_color, Adwaita theme_bg_color/theme_fg_color. */
static GtkCssProvider *g_theme_css;

static void theme_rgba(GtkStyleContext *ctx, const char *name,
                       const char *def, GdkRGBA *c) {
    char *n = g_strconcat("theme_", name, NULL);
    if (!gtk_style_context_lookup_color(ctx, n, c)
        && !gtk_style_context_lookup_color(ctx, name, c))
        gdk_rgba_parse(c, def);
    g_free(n);
}

static gboolean dock_theme_css(gpointer data) {
    (void)data;
    GtkStyleContext *ctx = gtk_widget_get_style_context(g_win);
    GdkRGBA bg, fg;
    theme_rgba(ctx, "bg_color", "#14161a", &bg);
    theme_rgba(ctx, "fg_color", "#ffffff", &fg);
    char *css = g_strdup_printf(
        "#cocon-dock { background: rgba(%d,%d,%d,0.92); border-radius: 16px; }"
        "#cocon-dock button:hover { background: rgba(%d,%d,%d,0.12); }",
        (int)(bg.red * 255), (int)(bg.green * 255), (int)(bg.blue * 255),
        (int)(fg.red * 255), (int)(fg.green * 255), (int)(fg.blue * 255));
    gtk_css_provider_load_from_data(g_theme_css, css, -1, NULL);
    g_free(css);
    return G_SOURCE_REMOVE;
}

/* the new theme is loaded when the setting changes: read it once idle */
static void on_theme_changed(GObject *o, GParamSpec *p, gpointer data) {
    (void)o; (void)p; (void)data;
    g_idle_add(dock_theme_css, NULL);
}

static void build_ui(void) {
    g_win = gtk_application_window_new(g_app);
    gtk_window_set_title(GTK_WINDOW(g_win), "Cocon Dock");
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "cocon-dock");
    gtk_window_set_decorated(GTK_WINDOW(g_win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(g_win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(g_win), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(g_win), TRUE);
    gtk_window_stick(GTK_WINDOW(g_win));
    /* DOCK window: taskbars never list it, even when the WM drops
     * _NET_WM_STATE (skip-taskbar) across a remap, as it does for sticky;
     * a NORMAL window showed up in lxpanel's task list now and then.
     * Openbox keeps a dock above, unfocused, on all desktops and leaves
     * placement to dock_position(). Never steal focus. */
    gtk_window_set_type_hint(GTK_WINDOW(g_win), GDK_WINDOW_TYPE_HINT_DOCK);
    gtk_window_set_accept_focus(GTK_WINDOW(g_win), FALSE);
    gtk_window_set_focus_on_map(GTK_WINDOW(g_win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(g_win), FALSE);
    /* Alpha-capable visual for real translucency, but only when a
     * compositor runs. Stock SliTaz LXDE starts none (xcompmgr autostart
     * is NotShowIn=LXDE) and drivers without RENDER for 32-bit windows
     * (vesa, fbdev) then never paint the bar: a plain black rectangle.
     * dock_shape() (XShape below) carries the rounded corners in both
     * cases; must precede realize/show. */
    GdkScreen *scr = gtk_widget_get_screen(g_win);
    GdkVisual *vis = (scr && gdk_screen_is_composited(scr))
        ? gdk_screen_get_rgba_visual(scr) : NULL;
    if (vis) gtk_widget_set_visual(g_win, vis);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "#cocon-dock button { border-radius: 12px; padding: 0; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gtk_widget_set_name(g_win, "cocon-dock");
    g_theme_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(g_theme_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    dock_theme_css(NULL);
    g_signal_connect(gtk_settings_get_default(), "notify::gtk-theme-name",
        G_CALLBACK(on_theme_changed), NULL);

    g_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(g_box), 12);
    gtk_container_add(GTK_CONTAINER(g_win), g_box);

    static const GtkTargetEntry targets[] = {
        { "text/uri-list", 0, 0 },
        { "text/plain", 0, 1 },
    };
    gtk_drag_dest_set(g_win, GTK_DEST_DEFAULT_ALL, targets, 2, GDK_ACTION_COPY);
    g_signal_connect(g_win, "drag-data-received",
        G_CALLBACK(on_data_received), NULL);
    /* Reposition once the real allocation is known (move only: no layout
     * mutation, so size-allocate is safe here, unlike rebuilds). */
    g_signal_connect(g_win, "size-allocate", G_CALLBACK(dock_position_cb), NULL);
}

/* ---------- file monitoring (sync with dash) ---------- */

static gboolean fav_debounced(gpointer u) {
    (void)u;
    g_fav_debounce = 0;
    if (dbg()) g_printerr("cocon-dock-debug: favorites changed, rebuild\n");
    rebuild_dock();
    return G_SOURCE_REMOVE;
}

static void on_fav_changed(GFileMonitor *m, GFile *f, GFile *o,
        GFileMonitorEvent e, gpointer u) {
    (void)m; (void)f; (void)o; (void)u;
    if (e == G_FILE_MONITOR_EVENT_CHANGED ||
        e == G_FILE_MONITOR_EVENT_CREATED ||
        e == G_FILE_MONITOR_EVENT_DELETED ||
        e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) {
        /* One save emits several events (file + dir monitors, hint pairs):
         * coalesce into a single rebuild, otherwise back-to-back rebuilds
         * flicker and fight over transient UI state. */
        if (g_fav_debounce) g_source_remove(g_fav_debounce);
        g_fav_debounce = g_timeout_add(150, fav_debounced, NULL);
    }
}

/* Installed apps changed (spk-add/spk-rm): re-read the .desktop list, so a
 * favorite added from the dash for a new app shows up, and a removed app
 * drops out. Buttons point into g_apps: detach them first. */
static gboolean apps_debounced(gpointer u) {
    (void)u;
    g_apps_debounce = 0;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_box));
    for (GList *l = kids; l; l = l->next)
        gtk_container_remove(GTK_CONTAINER(g_box), GTK_WIDGET(l->data));
    g_list_free(kids);
    g_ptr_array_free(g_order, TRUE);
    g_ptr_array_free(g_apps, TRUE);
    load_apps();
    rebuild_dock();
    if (dbg()) g_printerr("cocon-dock-debug: apps changed, %u apps, %u favs\n",
        g_apps->len, g_order->len);
    return G_SOURCE_REMOVE;
}

static void on_apps_changed(GAppInfoMonitor *m, gpointer u) {
    (void)m; (void)u;
    /* a package pulling deps fires several "changed": one reload */
    if (g_apps_debounce) g_source_remove(g_apps_debounce);
    g_apps_debounce = g_timeout_add(500, apps_debounced, NULL);
}

static void on_conf_changed(GFileMonitor *m, GFile *f, GFile *o,
        GFileMonitorEvent e, gpointer u) {
    (void)m; (void)f; (void)o; (void)u;
    if (e == G_FILE_MONITOR_EVENT_CHANGED ||
        e == G_FILE_MONITOR_EVENT_CREATED ||
        e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) {
        panel_bottom_read(&g_panel_bottom, &g_panel_h);
        int s = config_load_size();
        if (!g_size_cli && s != g_icon_size) {
            g_icon_size = s;
            if (dbg()) g_printerr("cocon-dock-debug: size -> %d\n", s);
            rebuild_dock();
        } else {
            dock_position();
        }
    }
}

static void on_panel_conf_changed(GFileMonitor *m, GFile *f, GFile *o,
        GFileMonitorEvent e, gpointer u) {
    (void)m; (void)f; (void)o; (void)u;
    if (e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
        e == G_FILE_MONITOR_EVENT_DELETED ||
        e == G_FILE_MONITOR_EVENT_CREATED ||
        e == G_FILE_MONITOR_EVENT_MOVED_IN) {
        panel_bottom_read(&g_panel_bottom, &g_panel_h);
        dock_position();
    }
}

static void watch_files(void) {
    char *panel_user = g_build_filename(g_get_user_config_dir(), "cocon",
                                        "panel.conf", NULL);
    const char *panel_paths[2] = { panel_user, "/etc/xdg/cocon/panel.conf" };
    for (int i = 0; i < 2; i++) {
        GFile *pf = g_file_new_for_path(panel_paths[i]);
        g_panel_mon[i] = g_file_monitor_file(pf, G_FILE_MONITOR_WATCH_MOVES,
                                             NULL, NULL);
        if (g_panel_mon[i])
            g_signal_connect(g_panel_mon[i], "changed",
                             G_CALLBACK(on_panel_conf_changed), NULL);
        g_object_unref(pf);
    }
    g_free(panel_user);
    char *fp = fav_path();
    GFile *f = g_file_new_for_path(fp);
    g_fav_mon = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
    if (g_fav_mon)
        g_signal_connect(g_fav_mon, "changed", G_CALLBACK(on_fav_changed), NULL);
    g_object_unref(f);
    g_free(fp);
    char *dp = g_build_filename(g_get_user_config_dir(), "cocon", NULL);
    GFile *d = g_file_new_for_path(dp);
    g_dir_mon = g_file_monitor_directory(d, G_FILE_MONITOR_NONE, NULL, NULL);
    if (g_dir_mon)
        g_signal_connect(g_dir_mon, "changed", G_CALLBACK(on_fav_changed), NULL);
    GFile *c = g_file_new_for_path(dp);
    g_free(dp);
    g_conf_mon = g_file_monitor(c, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (g_conf_mon)
        g_signal_connect(g_conf_mon, "changed", G_CALLBACK(on_conf_changed), NULL);
    g_object_unref(d);
    g_object_unref(c);
    g_signal_connect(g_app_info_monitor_get(), "changed",
        G_CALLBACK(on_apps_changed), NULL);
}

/* ---------- debug probe (no GUI driver needed) ---------- */

static void debug_dump(void) {
    if (!getenv("COCON_DOCK_DEBUG")) return;
    g_printerr("cocon-dock-debug: %u apps loaded, size=%d\n",
        g_apps->len, g_icon_size);
    GPtrArray *ids = favorites_read_ids();
    if (!ids) {
        g_printerr("cocon-dock-debug: no favorites file, defaults:\n");
        for (int i = 0; DEFAULT_FAVS[i]; i++)
            g_printerr("cocon-dock-debug: fav %s -> %s\n", DEFAULT_FAVS[i],
                find_app(DEFAULT_FAVS[i]) ? find_app(DEFAULT_FAVS[i])->name : "?");
    } else {
        for (guint i = 0; i < ids->len; i++)
            g_printerr("cocon-dock-debug: fav %s -> %s\n",
                (char *)ids->pdata[i],
                find_app(ids->pdata[i]) ? find_app(ids->pdata[i])->name : "?");
        g_ptr_array_free(ids, TRUE);
    }
    if (g_xdpy)
        g_printerr("cocon-dock-debug: busy=%d bottom=%d\n",
            has_window_on_current(), pointer_at_bottom());
}

/* ---------- application ---------- */

static void on_activate(GApplication *app, gpointer u) {
    (void)app; (void)u;
    if (g_daemon && !g_shown)
        return; /* daemon: the poll loop decides */
    dock_toggle();
}

static void on_startup(GApplication *app, gpointer u) {
    (void)app; (void)u;
    g_unsetenv("GDK_GL");   /* read by gtk_init, not for launched apps */
    if (!g_size_cli) g_icon_size = config_load_size();
    panel_bottom_read(&g_panel_bottom, &g_panel_h);
    load_apps();
    build_ui();
    rebuild_dock();
    watch_files();
    debug_dump();
    if (g_daemon)
        daemon_start();
}

static gint on_cmdline(GApplication *app, GApplicationCommandLine *cl,
        gpointer u) {
    (void)u;
    int argc;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    gboolean do_toggle = FALSE, do_show = FALSE, do_hide = FALSE;
    gboolean do_quit = FALSE, do_prefs = FALSE;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--toggle")) do_toggle = TRUE;
        else if (!strcmp(argv[i], "--show")) do_show = TRUE;
        else if (!strcmp(argv[i], "--hide")) do_hide = TRUE;
        else if (!strcmp(argv[i], "--quit") || !strcmp(argv[i], "-q")) do_quit = TRUE;
        else if (!strcmp(argv[i], "--daemon")) g_daemon = TRUE;
        else if (!strcmp(argv[i], "--prefs")) do_prefs = TRUE;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            g_icon_size = clamp_size(atoi(argv[++i]));
            g_size_cli = TRUE;
        }
    }
    g_strfreev(argv);
    if (do_quit) { g_application_quit(app); return 0; }
    if (g_size_cli && g_box) rebuild_dock();
    if (do_hide) dock_hide();
    else if (do_show) dock_show();
    else if (do_toggle) dock_toggle();
    else if (!do_prefs) g_application_activate(app);
    if (do_prefs) prefs_show();
    return 0;
}

int main(int argc, char **argv) {
    /* Large buffers in their own mmap, given back on free: glibc's dynamic
     * threshold would move them into the heap of this long-lived process,
     * which never shrinks (about 2 MiB less per tool). */
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    /* No accessibility bus on SliTaz: cut the atk bridge before GTK init. */
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    /* GTK 3 loads libGL and the Mesa driver when it opens the display,
     * only to pick visuals: about 2.5 MiB per process, and we never draw
     * with GL. Dropped again at startup, so launched apps keep GL. */
    g_setenv("GDK_GL", "disable", TRUE);
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--daemon")) g_daemon = TRUE;
        if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            g_icon_size = clamp_size(atoi(argv[++i]));
            g_size_cli = TRUE;
        }
    }

    /* turned off in the preferences: the autostart entry stays, the
     * daemon just does not run (cocon-prefs turns it back on) */
    if (g_daemon && !config_load_enabled())
        return 0;

    g_app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g_app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(g_app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(g_app, "command-line", G_CALLBACK(on_cmdline), NULL);
    int st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    return st;
}
