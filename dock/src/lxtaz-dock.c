/* lxtaz-dock — bottom dock launcher for SliTaz + LXDE/Openbox.
 *
 * - Centered bottom bar with big icons (default 48px) for "favorite" apps.
 * - Favorites are shared with lxtaz-dash: one desktop-id per line in
 *   ~/.config/lxtaz/favorites, live-reloaded on both sides (GFileMonitor).
 * - Autohide (daemon mode): shown when no normal window is mapped on the
 *   current desktop, hidden otherwise; touching the bottom edge with the
 *   pointer reveals it. Pure overlay: no strut, maximized windows keep
 *   their geometry (EWMH polling over Xlib, no extra dependency).
 * - Single-instance via GtkApplication: `lxtaz-dock --toggle` etc.
 * - `lxtaz-dock --daemon`: background + autohide loop (XDG autostart).
 * - `lxtaz-dock --prefs`: on/off switch, favorites list + icon size
 *   (menu entry). Off is `enabled=false` in ~/.config/lxtaz/dock.conf:
 *   the autostarted daemon then exits at once.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, glib, X11 (already on SliTaz).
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
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "lxtaz-dock"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID "org.slitaz.lxtaz.dock"
#define POLL_MS 200
#define EDGE_PX 4           /* pointer within EDGE_PX of screen bottom = reveal */
#define HOLD_PX 140         /* dock zone: pointer this close to bottom keeps it */
#define HOLD_MS 2500        /* grace period after the pointer leaves the zone */
#define CLICK_HOLD_MS 600   /* bridge launch flicker after an icon click */
#define SIZE_MIN 32
#define SIZE_MAX 96
#define SIZE_DEFAULT 48

typedef struct {
    GAppInfo  *info;        /* owned ref */
    char      *id;          /* desktop-id, e.g. "midori.desktop" */
    char      *name;
    char      *comment;
    GIcon     *icon;        /* owned ref (may be NULL) */
    GtkWidget *btn;         /* dock button (our ref while attached) */
} LxtazFav;

/* Last resort when neither ~/.config/lxtaz/favorites nor the system
 * default /etc/xdg/lxtaz/favorites exists (same list as data/favorites).
 * In-memory only: the user file is written on the first change. */
static const char *DEFAULT_FAVS[] = {
    "tazterm.desktop",
    "lxtaz-files.desktop",
    "tazhelper.desktop",
    "filature-report.desktop",
    NULL
};

static GtkApplication *g_app;
static GtkWidget *g_win, *g_box;
static GPtrArray *g_apps;           /* LxtazFav* (all visible apps) */
static GPtrArray *g_order;          /* LxtazFav* in favorites order (no ownership) */
static int g_icon_size = SIZE_DEFAULT;
static gboolean g_daemon = FALSE;
static gboolean g_shown = FALSE;
static gint64 g_hold_until = 0;     /* monotonic: revealed bar stays till then */
static gboolean g_pending_hide = FALSE; /* icon clicked: hide once its window maps */
static gboolean g_size_cli = FALSE; /* --size given: file changes ignored */
static Display *g_xdpy = NULL;
static GFileMonitor *g_fav_mon = NULL, *g_dir_mon = NULL, *g_conf_mon = NULL;
static GtkWidget *g_prefs = NULL, *g_prefs_list = NULL, *g_prefs_size = NULL;
static GtkWidget *g_prefs_search = NULL, *g_prefs_cands = NULL;
static const char *g_selected_id = NULL; /* fav id selected in prefs (stable
  across rebuilds; points into LxtazFav.id, valid for app lifetime) */
static guint g_fav_debounce = 0; /* coalesce monitor event bursts */
static guint g_apps_debounce = 0; /* same, for installed apps changes */
static GHashTable *g_icon24 = NULL; /* id -> 24px GdkPixbuf, prefs session cache */
static void prefs_refresh(void);
static void prefs_show(void);
static void prefs_cands_refresh(void);
static void dock_position(void);
static gboolean mapped_in_x(void);
static void dock_shape(void);

static gboolean dbg(void) {
    return getenv("LXTAZ_DOCK_DEBUG") != NULL;
}

/* ---------- favorites file (~/.config/lxtaz/favorites) ---------- */

static char *fav_path(void) {
    return g_build_filename(g_get_user_config_dir(), "lxtaz", "favorites", NULL);
}

static char *conf_path(void) {
    return g_build_filename(g_get_user_config_dir(), "lxtaz", "dock.conf", NULL);
}

/* Ordered desktop-ids (dedup, "#" comments + blanks skipped) from the user
 * file, else from the system default /etc/xdg/lxtaz/favorites (shipped by
 * the package, overlaid by the distro flavors). NULL = neither exists
 * (caller falls back to DEFAULT_FAVS). */
static GPtrArray *favorites_read_ids(void) {
    char *p = fav_path();
    char *c = NULL;
    gboolean ok = g_file_get_contents(p, &c, NULL, NULL);
    g_free(p);
    const char * const *dirs = g_get_system_config_dirs();
    for (int i = 0; !ok && dirs[i]; i++) {
        p = g_build_filename(dirs[i], "lxtaz", "favorites", NULL);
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

static LxtazFav *find_app(const char *id) {
    if (!id) return NULL;
    for (guint i = 0; i < g_apps->len; i++) {
        LxtazFav *a = g_apps->pdata[i];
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
    const char *env = getenv("LXTAZ_DOCK_SIZE");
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

static void config_save_size(int size) {
    char *p = conf_path();
    char *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL); /* keep other keys */
    g_key_file_set_integer(kf, "dock", "size", clamp_size(size));
    gsize len = 0;
    char *data = g_key_file_to_data(kf, &len, NULL);
    if (data) g_file_set_contents(p, data, -1, NULL);
    g_free(data);
    g_key_file_free(kf);
    g_free(p);
}

/* [dock] enabled=false: the user turned the dock off in the preferences,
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

static void config_save_enabled(gboolean on) {
    char *p = conf_path();
    char *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL); /* keep other keys */
    g_key_file_set_boolean(kf, "dock", "enabled", on);
    gsize len = 0;
    char *data = g_key_file_to_data(kf, &len, NULL);
    if (data) g_file_set_contents(p, data, -1, NULL);
    g_free(data);
    g_key_file_free(kf);
    g_free(p);
}

/* ---------- apps ---------- */

static void fav_free(LxtazFav *a) {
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
        LxtazFav *a = g_new0(LxtazFav, 1);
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
            LxtazFav *a = find_app(DEFAULT_FAVS[i]);
            if (a) g_ptr_array_add(g_order, a);
        }
    } else {
        for (guint i = 0; i < ids->len; i++) {
            LxtazFav *a = find_app(ids->pdata[i]);
            if (a) g_ptr_array_add(g_order, a);
        }
        g_ptr_array_free(ids, TRUE);
    }
}

/* ---------- icons ---------- */

/* Normalize any pixbuf to size x size: keep-ratio scale + center on a
 * transparent canvas (same recipe as lxtaz-dash, parameterized). */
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

/* `tazbox su CMD` entries (spk-gui, trame-gui...) run through lxtaz-su
 * when installed (doas, the admin's own password). TRUE when handled
 * here, *err set if the spawn failed. */
static gboolean launch_su(GAppInfo *info, GError **err) {
    const char *cl = g_app_info_get_commandline(info);
    char *su = cl && g_str_has_prefix(cl, "tazbox su ")
        ? g_find_program_in_path("lxtaz-su") : NULL;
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

static void launch_fav(LxtazFav *a) {
    GError *err = NULL;
    if (launch_su(a->info, &err)) {
        if (err) {
            g_warning("lxtaz-dock: failed to launch '%s': %s", a->name, err->message);
            g_clear_error(&err);
        }
        return;
    }
    GdkAppLaunchContext *ctx = gdk_display_get_app_launch_context(
        gtk_widget_get_display(g_win));
    if (!g_app_info_launch(a->info, NULL, G_APP_LAUNCH_CONTEXT(ctx), &err)) {
        g_warning("lxtaz-dock: failed to launch '%s': %s", a->name,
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
    launch_fav((LxtazFav *)u);
}

/* Right-click a dock icon: remove it from favorites. */
static gboolean on_btn_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    if (e->type != GDK_BUTTON_PRESS || e->button != 3) return FALSE;
    LxtazFav *a = (LxtazFav *)u;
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
    /* One-shot menu: destroy it once dismissed (chosen or cancelled). */
    g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)e);
    return TRUE;
}

/* Raw icon pixels at ~size px (caller frees, may be NULL). */
static GdkPixbuf *raw_icon_at(LxtazFav *a, int size) {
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

/* 24px normalized icon for prefs rows, cached per prefs session. */
#define CAND_ICON 24
static GdkPixbuf *icon24_for(LxtazFav *a) {
    if (!g_icon24)
        g_icon24 = g_hash_table_new_full(g_str_hash, g_str_equal,
            g_free, g_object_unref);
    GdkPixbuf *pb = g_hash_table_lookup(g_icon24, a->id);
    if (pb) return pb;
    GdkPixbuf *raw = raw_icon_at(a, CAND_ICON);
    GdkPixbuf *norm = icon_normalized(raw, CAND_ICON);
    if (raw) g_object_unref(raw);
    if (norm) g_hash_table_insert(g_icon24, g_strdup(a->id), norm);
    return norm; /* NULL ok: caller falls back to icon name */
}

static GtkWidget *make_btn(LxtazFav *a) {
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
        LxtazFav *a = g_apps->pdata[i];
        if (a->btn) { g_object_unref(a->btn); a->btn = NULL; }
    }
    for (guint i = 0; i < g_order->len; i++) {
        LxtazFav *a = g_order->pdata[i];
        a->btn = make_btn(a);
        g_object_ref_sink(a->btn);
        gtk_container_add(GTK_CONTAINER(g_box), a->btn);
    }
    gtk_widget_show_all(g_box);
    if (g_prefs && gtk_widget_is_visible(g_prefs))
        prefs_refresh();
    dock_position();
}

/* ---------- show / hide / position ---------- */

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
        g.y + g.height - h - 10);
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
    if (dbg()) g_printerr("lxtaz-dock-debug: shape %dx%d -> %d rects\n",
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

/* Fullscreen window on the current desktop? The dock stays off then:
 * revealing above a fullscreen app makes no sense. */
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
        if (window_is_hidden(wins[i])) continue;
        if (!window_is_normal(wins[i])) continue;
        if (window_has_state(wins[i], "_NET_WM_STATE_FULLSCREEN"))
            found = TRUE;
    }
    XFree(data);
    return found;
}

/* Pointer height (root Y) on the primary monitor, -1 on failure. */
static int pointer_y(void) {
    if (!g_xdpy) return -1;
    Window root = DefaultRootWindow(g_xdpy), child = 0;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    if (!XQueryPointer(g_xdpy, root, &root, &child,
            &rx, &ry, &wx, &wy, &mask))
        return -1;
    return ry;
}

static int monitor_bottom(void) {
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = d ? gdk_display_get_primary_monitor(d) : NULL;
    GdkRectangle g = { 0, 0, 800, 600 };
    if (m) gdk_monitor_get_geometry(m, &g);
    return g.y + g.height;
}

/* Pointer touching the bottom edge of the primary monitor? */
static gboolean pointer_at_bottom(void) {
    int ry = pointer_y();
    return ry >= 0 && ry >= monitor_bottom() - EDGE_PX;
}

/* Pointer inside the dock zone (bar + approach margin)? */
static gboolean pointer_in_zone(void) {
    int ry = pointer_y();
    return ry >= 0 && ry >= monitor_bottom() - HOLD_PX;
}

static gboolean poll_cb(gpointer u) {
    (void)u;
    if (!g_daemon) return G_SOURCE_CONTINUE;
    gboolean busy = has_window_on_current();
    gint64 now = g_get_monotonic_time();
    if (dbg())
        g_printerr("lxtaz-dock-debug: busy=%d shown=%d size=%d n=%u\n",
            busy, g_shown, g_icon_size, g_order ? g_order->len : 0);
    if (!busy) {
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
    } else if (has_fullscreen_on_current()) {
        /* Fullscreen app: dock stays off, no edge reveal. */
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

/* ---------- preferences: favorites list + icon size ---------- */

static gint prefs_selected(void) {
    if (!g_prefs_list) return -1;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(g_prefs_list));
    gint idx = -1;
    int i = 0;
    for (GList *l = rows; l; l = l->next, i++) {
        GtkListBoxRow *r = GTK_LIST_BOX_ROW(l->data);
        if (gtk_list_box_row_is_selected(r)) { idx = i; break; }
    }
    g_list_free(rows);
    return idx;
}

static void prefs_refresh(void) {
    if (!g_prefs) return;
    /* Snapshot: clearing the rows below fires selected-rows-changed(NULL). */
    const char *want = g_selected_id;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(g_prefs_list));
    for (GList *l = rows; l; l = l->next)
        gtk_container_remove(GTK_CONTAINER(g_prefs_list), GTK_WIDGET(l->data));
    g_list_free(rows);
    sync_order();
    for (guint i = 0; i < g_order->len; i++) {
        LxtazFav *a = g_order->pdata[i];
        GtkWidget *row = gtk_list_box_row_new();
        g_object_set_data(G_OBJECT(row), "fid", a->id);
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_container_add(GTK_CONTAINER(row), h);
        GtkWidget *lab = gtk_label_new(a->name);
        gtk_widget_set_halign(lab, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(h), lab, TRUE, TRUE, 0);
        GtkWidget *id = gtk_label_new(a->id);
        gtk_style_context_add_class(gtk_widget_get_style_context(id),
            "dim-label");
        gtk_box_pack_start(GTK_BOX(h), id, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(g_prefs_list), row);
    }
    gtk_widget_show_all(g_prefs_list);
    /* Restore the selection by id: survives any number of rebuilds
     * (monitor bursts, external dash edits, moves). */
    if (want) {
        GList *rs = gtk_container_get_children(GTK_CONTAINER(g_prefs_list));
        for (GList *l = rs; l; l = l->next) {
            const char *fid = g_object_get_data(G_OBJECT(l->data), "fid");
            if (fid && !strcmp(fid, want)) {
                gtk_list_box_select_row(GTK_LIST_BOX(g_prefs_list),
                    GTK_LIST_BOX_ROW(l->data));
                break;
            }
        }
        g_list_free(rs);
    }
    prefs_cands_refresh();
}

/* Track the user's selection (user-driven AND programmatic: same id). */
static void on_favlist_sel(GtkListBox *box, gpointer u) {
    (void)u;
    GtkListBoxRow *sel = gtk_list_box_get_selected_row(box);
    g_selected_id = sel ?
        g_object_get_data(G_OBJECT(sel), "fid") : NULL;
}

/* Candidate rows: non-favorite apps matching the search, icon + [+].
 * Fixed-height scrolled list, no fullscreen popup. */
static void prefs_cands_refresh(void) {
    if (!g_prefs_cands) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(g_prefs_cands));
    for (GList *l = rows; l; l = l->next)
        gtk_container_remove(GTK_CONTAINER(g_prefs_cands), GTK_WIDGET(l->data));
    g_list_free(rows);
    const char *q = g_prefs_search ?
        gtk_entry_get_text(GTK_ENTRY(g_prefs_search)) : "";
    char *fq = g_utf8_casefold(q, -1);
    GPtrArray *ids = favorites_read_ids();
    for (guint i = 0; i < g_apps->len; i++) {
        LxtazFav *a = g_apps->pdata[i];
        gboolean has = FALSE;
        if (!ids) {
            for (int k = 0; DEFAULT_FAVS[k]; k++)
                if (!strcmp(DEFAULT_FAVS[k], a->id)) { has = TRUE; break; }
        } else {
            for (guint k = 0; k < ids->len; k++)
                if (!strcmp(ids->pdata[k], a->id)) { has = TRUE; break; }
        }
        if (has) continue;
        if (fq[0]) {
            char *fn = g_utf8_casefold(a->name, -1);
            gboolean ok = strstr(fn, fq) != NULL;
            g_free(fn);
            if (!ok) continue;
        }
        GtkWidget *row = gtk_list_box_row_new();
        gtk_widget_set_can_focus(row, FALSE);
        GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_container_add(GTK_CONTAINER(row), h);
        GtkWidget *img = gtk_image_new();
        gtk_widget_set_size_request(img, CAND_ICON, CAND_ICON);
        GdkPixbuf *pb = icon24_for(a);
        if (pb)
            gtk_image_set_from_pixbuf(GTK_IMAGE(img), pb);
        else {
            gtk_image_set_from_icon_name(GTK_IMAGE(img),
                "application-x-executable", GTK_ICON_SIZE_MENU);
            gtk_image_set_pixel_size(GTK_IMAGE(img), CAND_ICON);
        }
        gtk_box_pack_start(GTK_BOX(h), img, FALSE, FALSE, 0);
        GtkWidget *lab = gtk_label_new(a->name);
        gtk_widget_set_halign(lab, GTK_ALIGN_START);
        gtk_label_set_ellipsize(GTK_LABEL(lab), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(h), lab, TRUE, TRUE, 0);
        GtkWidget *add = gtk_button_new_from_icon_name("list-add",
            GTK_ICON_SIZE_MENU);
        gtk_button_set_relief(GTK_BUTTON(add), GTK_RELIEF_NONE);
        gtk_widget_set_can_focus(add, FALSE);
        gtk_widget_set_tooltip_text(add, a->id);
        g_signal_connect_swapped(add, "clicked",
            G_CALLBACK(favorites_add), a->id);
        gtk_box_pack_start(GTK_BOX(h), add, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(g_prefs_cands), row);
    }
    if (ids) g_ptr_array_free(ids, TRUE);
    g_free(fq);
    gtk_widget_show_all(g_prefs_cands);
}

static void on_prefs_destroy(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    g_prefs = g_prefs_list = g_prefs_search = g_prefs_cands = g_prefs_size = NULL;
    g_clear_pointer(&g_icon24, g_hash_table_destroy);
    /* the hidden dock window keeps the application alive: without the
     * daemon (prefs from the menu, or dock just turned off) leave now */
    if (!g_daemon)
        g_application_quit(G_APPLICATION(g_app));
}

static void on_prefs_remove(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    gint idx = prefs_selected();
    if (idx < 0 || (guint)idx >= g_order->len) return;
    /* Pre-select the neighbor: it survives the rebuild by id. */
    guint n = g_order->len;
    LxtazFav *next = (guint)(idx + 1) < n ?
        g_order->pdata[idx + 1] : NULL;
    if (!next && idx > 0)
        next = g_order->pdata[idx - 1];
    g_selected_id = next ? next->id : NULL;
    favorites_remove(((LxtazFav *)g_order->pdata[idx])->id);
}

static void on_prefs_move(GtkButton *b, gpointer u) {
    (void)b;
    int dir = GPOINTER_TO_INT(u);
    gint idx = prefs_selected();
    if (idx < 0 || (guint)idx >= g_order->len) return;
    gint j = idx + dir;
    if (j < 0 || (guint)j >= g_order->len) return;
    GPtrArray *ids = favorites_read_ids();
    if (!ids) {
        ids = g_ptr_array_new_with_free_func(g_free);
        for (guint i = 0; i < g_order->len; i++)
            g_ptr_array_add(ids, g_strdup(((LxtazFav *)g_order->pdata[i])->id));
    }
    /* Locate both rows by id: the file may hold ids with no installed
     * app (skipped by g_order), so list indexes are not file indexes. */
    const char *a = ((LxtazFav *)g_order->pdata[idx])->id;
    const char *c = ((LxtazFav *)g_order->pdata[j])->id;
    gint ia = -1, ic = -1;
    for (guint i = 0; i < ids->len; i++) {
        if (!strcmp(ids->pdata[i], a)) ia = i;
        else if (!strcmp(ids->pdata[i], c)) ic = i;
    }
    if (ia >= 0 && ic >= 0) {
        gpointer tmp = ids->pdata[ia];
        ids->pdata[ia] = ids->pdata[ic];
        ids->pdata[ic] = tmp;
        favorites_write_ids(ids);
    }
    g_ptr_array_free(ids, TRUE);
}

static void prefs_apply_size(void) {
    int s = clamp_size(gtk_spin_button_get_value_as_int(
        GTK_SPIN_BUTTON(g_prefs_size)));
    if (s == g_icon_size) return;
    g_icon_size = s;
    config_save_size(s); /* monitor fires too; direct rebuild wins the race */
    rebuild_dock();
}

/* Daemon mode on/off inside the running instance: the preferences switch
 * starts the dock right away (prefs opened from the menu, no daemon) or
 * stops it (the process ends when the preferences window closes). */
static guint g_poll_id = 0;
static gboolean g_held = FALSE;

static void daemon_start(void) {
    g_daemon = TRUE;
    if (!g_xdpy) {
        g_xdpy = XOpenDisplay(NULL);
        if (!g_xdpy)
            g_warning("lxtaz-dock: cannot open X display, no autohide");
    }
    if (!g_poll_id)
        g_poll_id = g_timeout_add(POLL_MS, poll_cb, NULL);
    if (!g_held) {
        g_application_hold(G_APPLICATION(g_app));
        g_held = TRUE;
    }
}

static void daemon_stop(void) {
    g_daemon = FALSE;
    dock_hide();
    if (g_held) {
        g_application_release(G_APPLICATION(g_app));
        g_held = FALSE;
    }
}

static void on_prefs_enabled(GObject *sw, GParamSpec *ps, gpointer u) {
    (void)ps; (void)u;
    gboolean on = gtk_switch_get_active(GTK_SWITCH(sw));
    config_save_enabled(on);
    if (on) daemon_start();
    else daemon_stop();
}

static void prefs_show(void) {
    if (g_prefs) {
        gtk_window_present(GTK_WINDOW(g_prefs));
        return;
    }
    g_prefs = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g_prefs), _("LXTaz Dock preferences"));
    gtk_window_set_icon_name(GTK_WINDOW(g_prefs), "lxtaz-dock");
    /* roomy, but never taller than the work area (768 px screens) */
    GdkRectangle wa = { 0, 0, 1024, 768 };
    GdkMonitor *mon = gdk_display_get_primary_monitor(gdk_display_get_default());
    if (mon) gdk_monitor_get_workarea(mon, &wa);
    gtk_window_set_default_size(GTK_WINDOW(g_prefs), 680, MIN(720, wa.height - 80));
    gtk_window_set_position(GTK_WINDOW(g_prefs), GTK_WIN_POS_CENTER);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(g_prefs), TRUE);
    gtk_window_stick(GTK_WINDOW(g_prefs));
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(v), 12);
    gtk_container_add(GTK_CONTAINER(g_prefs), v);

    GtkWidget *erow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(v), erow, FALSE, FALSE, 0);
    GtkWidget *elab = gtk_label_new(_("Show the dock (started with the session)"));
    gtk_widget_set_halign(elab, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(erow), elab, TRUE, TRUE, 0);
    GtkWidget *esw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(esw), config_load_enabled());
    gtk_widget_set_valign(esw, GTK_ALIGN_CENTER);
    gtk_box_pack_end(GTK_BOX(erow), esw, FALSE, FALSE, 0);
    g_signal_connect(esw, "notify::active", G_CALLBACK(on_prefs_enabled), NULL);

    GtkWidget *llab = gtk_label_new(_("Favorite applications:"));
    gtk_widget_set_halign(llab, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(v), llab, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    /* No overlay scrolling: the floating arrows eat clicks on row buttons. */
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll),
        FALSE);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_pack_start(GTK_BOX(v), scroll, TRUE, TRUE, 0);
    g_prefs_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_prefs_list),
        GTK_SELECTION_SINGLE);
    /* NOTE: no show-separators API in GTK 3.22 — row CSS carries affordance */
    gtk_style_context_add_class(gtk_widget_get_style_context(g_prefs_list),
        "fav-list");
    g_signal_connect(g_prefs_list, "selected-rows-changed",
        G_CALLBACK(on_favlist_sel), NULL);
    gtk_container_add(GTK_CONTAINER(scroll), g_prefs_list);

    GtkWidget *alab = gtk_label_new(_("Add an application:"));
    gtk_widget_set_halign(alab, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(v), alab, FALSE, FALSE, 0);
    g_prefs_search = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_prefs_search),
        _("Search applications…"));
    gtk_box_pack_start(GTK_BOX(v), g_prefs_search, FALSE, FALSE, 0);
    g_signal_connect_swapped(g_prefs_search, "search-changed",
        G_CALLBACK(prefs_cands_refresh), NULL);
    GtkWidget *cscroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(cscroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    /* Same: overlay arrows cover the [+] buttons of the first rows. */
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(cscroll),
        FALSE);
    /* Scrolls inside prefs (no fullscreen popup), shares the height
     * with the favorites list. */
    gtk_widget_set_size_request(cscroll, -1, 180);
    gtk_box_pack_start(GTK_BOX(v), cscroll, TRUE, TRUE, 0);
    g_prefs_cands = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_prefs_cands),
        GTK_SELECTION_NONE);
    gtk_container_add(GTK_CONTAINER(cscroll), g_prefs_cands);

    GtkWidget *ops = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(v), ops, FALSE, FALSE, 0);
    GtkWidget *up = gtk_button_new_with_label(_("Up"));
    GtkWidget *down = gtk_button_new_with_label(_("Down"));
    GtkWidget *rm = gtk_button_new_with_label(_("Remove"));
    gtk_box_pack_start(GTK_BOX(ops), up, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(ops), down, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(ops), rm, TRUE, TRUE, 0);
    g_signal_connect(up, "clicked", G_CALLBACK(on_prefs_move),
        GINT_TO_POINTER(-1));
    g_signal_connect(down, "clicked", G_CALLBACK(on_prefs_move),
        GINT_TO_POINTER(1));
    g_signal_connect(rm, "clicked", G_CALLBACK(on_prefs_remove), NULL);

    GtkWidget *srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(v), srow, FALSE, FALSE, 0);
    GtkWidget *slab = gtk_label_new(_("Icon size (px):"));
    gtk_box_pack_start(GTK_BOX(srow), slab, FALSE, FALSE, 0);
    g_prefs_size = gtk_spin_button_new_with_range(SIZE_MIN, SIZE_MAX, 8);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(g_prefs_size), g_icon_size);
    gtk_box_pack_start(GTK_BOX(srow), g_prefs_size, FALSE, FALSE, 0);
    g_signal_connect_swapped(g_prefs_size, "value-changed",
        G_CALLBACK(prefs_apply_size), NULL);

    g_signal_connect(g_prefs, "destroy", G_CALLBACK(on_prefs_destroy), NULL);
    prefs_refresh();
    gtk_widget_show_all(g_prefs);
}

/* ---------- UI construction ---------- */

/* Dock colors follow the GTK theme: lxtaz-ctrl's dark/light switch only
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
        "#lxtaz-dock { background: rgba(%d,%d,%d,0.92); border-radius: 16px; }"
        "#lxtaz-dock button:hover { background: rgba(%d,%d,%d,0.12); }",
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
    gtk_window_set_title(GTK_WINDOW(g_win), "Lxtaz Dock");
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "lxtaz-dock");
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
        "#lxtaz-dock button { border-radius: 12px; padding: 0; }"
        /* prefs favorites list: hover and selection colors come from
         * the theme (SliTaz themes style list rows since 2026-10) */
        ".fav-list row { padding: 3px 6px; }"
        ".dim-label { color: #888; font-size: 11px; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gtk_widget_set_name(g_win, "lxtaz-dock");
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
    if (dbg()) g_printerr("lxtaz-dock-debug: favorites changed, rebuild\n");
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
 * drops out. Buttons and prefs rows point into g_apps: detach the buttons
 * first, keep the prefs selection by id. */
static gboolean apps_debounced(gpointer u) {
    (void)u;
    g_apps_debounce = 0;
    char *sel = g_strdup(g_selected_id);
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_box));
    for (GList *l = kids; l; l = l->next)
        gtk_container_remove(GTK_CONTAINER(g_box), GTK_WIDGET(l->data));
    g_list_free(kids);
    g_ptr_array_free(g_order, TRUE);
    g_ptr_array_free(g_apps, TRUE);
    load_apps();
    LxtazFav *a = sel ? find_app(sel) : NULL;
    g_selected_id = a ? a->id : NULL;
    g_free(sel);
    rebuild_dock();
    if (dbg()) g_printerr("lxtaz-dock-debug: apps changed, %u apps, %u favs\n",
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
    if (g_size_cli) return; /* explicit --size wins over the file */
    if (e == G_FILE_MONITOR_EVENT_CHANGED ||
        e == G_FILE_MONITOR_EVENT_CREATED ||
        e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) {
        int s = config_load_size();
        if (s != g_icon_size) {
            g_icon_size = s;
            if (dbg()) g_printerr("lxtaz-dock-debug: size -> %d\n", s);
            rebuild_dock();
        }
    }
}

static void watch_files(void) {
    char *fp = fav_path();
    GFile *f = g_file_new_for_path(fp);
    g_fav_mon = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
    if (g_fav_mon)
        g_signal_connect(g_fav_mon, "changed", G_CALLBACK(on_fav_changed), NULL);
    g_object_unref(f);
    g_free(fp);
    char *dp = g_build_filename(g_get_user_config_dir(), "lxtaz", NULL);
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
    if (!getenv("LXTAZ_DOCK_DEBUG")) return;
    g_printerr("lxtaz-dock-debug: %u apps loaded, size=%d\n",
        g_apps->len, g_icon_size);
    GPtrArray *ids = favorites_read_ids();
    if (!ids) {
        g_printerr("lxtaz-dock-debug: no favorites file, defaults:\n");
        for (int i = 0; DEFAULT_FAVS[i]; i++)
            g_printerr("lxtaz-dock-debug: fav %s -> %s\n", DEFAULT_FAVS[i],
                find_app(DEFAULT_FAVS[i]) ? find_app(DEFAULT_FAVS[i])->name : "?");
    } else {
        for (guint i = 0; i < ids->len; i++)
            g_printerr("lxtaz-dock-debug: fav %s -> %s\n",
                (char *)ids->pdata[i],
                find_app(ids->pdata[i]) ? find_app(ids->pdata[i])->name : "?");
        g_ptr_array_free(ids, TRUE);
    }
    if (g_xdpy)
        g_printerr("lxtaz-dock-debug: busy=%d bottom=%d\n",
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
    if (!g_size_cli) g_icon_size = config_load_size();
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
    /* No accessibility bus on SliTaz: cut the atk bridge before GTK init. */
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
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
     * daemon just does not run (menu entry: lxtaz-dock --prefs) */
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
