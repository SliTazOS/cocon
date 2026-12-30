/* cocon-dash — lightweight GNOME-style GTK3 menu/launcher for SliTaz + LXDE/Openbox.
 *
 * - Fullscreen overlay, instant search, .desktop app grid.
 * - Single-instance via GtkApplication: `cocon-dash --toggle` toggles the menu.
 * - `cocon-dash --daemon`: stays in background and watches the key stream with
 *   XRecord (no grab: Openbox keeps its Super+key bindings); a lone Super
 *   press/release toggles the menu (like GNOME).
 * - Fallback without the daemon: Openbox keybind Super_L -> `cocon-dash --toggle`
 *   (cold start is ~60 ms, the instance then stays resident).
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, glib, X11 (already on SliTaz LXDE).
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
#include <errno.h>
#include <locale.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/Xproto.h>
#include <X11/extensions/record.h>
#include <pthread.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-dash"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID "org.slitaz.cocon.dash"

typedef struct {
    GAppInfo   *info;        /* owned ref */
    char       *name;        /* display name */
    char       *comment;     /* description */
    char       *folded;      /* name+comment+keywords+exec, casefolded, for search */
    char       *cats;        /* .desktop Categories=, ";" separated */
    GIcon      *icon;        /* owned ref (may be NULL) */
    GtkWidget  *tile;        /* grid button (detached when filtered out) */
} CoconApp;

static GtkApplication *g_app;
static GtkWidget *g_win, *g_search, *g_grid, *g_sidebar, *g_count;
static GtkWidget *g_pkg_search = NULL; /* "Search in packages" (empty grid) */
static GtkWidget *g_pkg_label = NULL;  /* its label */
static GAppInfo *g_pkg_info = NULL;  /* spk-gui.desktop, NULL = not installed */
static GPtrArray *g_apps;            /* CoconApp* */
static gboolean g_apps_dirty = FALSE; /* installed apps changed, reload on show */
static char *g_cat = NULL;           /* active category, NULL = All */
static char **g_words = NULL;        /* searched words (folded), NULL = no filter */
static int g_sel = 0;                /* selected tile, index among the matching apps */
static gboolean g_preedit = FALSE;   /* input method composing in the search field */
/* Favorites, shared with cocon-dock (~/.config/cocon/favorites). */
static const char FAV_KEY[] = "__favorites__";
static GHashTable *g_favs = NULL;    /* set of desktop-ids */
static GFileMonitor *g_fav_mon = NULL, *g_fav_dirmon = NULL;
static gboolean g_daemon = FALSE;
static volatile gboolean g_super_armed = FALSE;
static volatile gboolean g_other_key = FALSE;

/* ---------- categories (labels are translatable, keys are freedesktop spec) ---------- */
static const char *CATS[][2] = {
    { NULL,            N_("All") },
    { "__favorites__", N_("Favorites") },
    { "AudioVideo",    N_("Multimedia") },
    { "Network",       N_("Internet") },
    { "Office",        N_("Office") },
    { "Graphics",      N_("Graphics") },
    { "Game",          N_("Games") },
    { "Utility",       N_("Accessories") },
    { "System",        N_("System") },
    { "Settings",      N_("Preferences") },
    { "Development",   N_("Development") },
    { "Documentation", N_("Documentation") },
    { NULL, NULL }
};

/* Search normalization: plain casefold (cheap, good enough for SliTaz). */
static char *fold_str(const char *s) {
    if (!s) return g_strdup("");
    return g_utf8_casefold(s, -1);
}

/* Build the search string of an app. */
static char *build_folded(GAppInfo *info, const char *cats) {
    GString *gs = g_string_new(NULL);
    char *n = fold_str(g_app_info_get_name(info));
    char *d = fold_str(g_app_info_get_description(info));
    char *e = fold_str(g_app_info_get_executable(info));
    g_string_append(gs, n); g_string_append_c(gs, ' ');
    g_string_append(gs, d); g_string_append_c(gs, ' ');
    g_string_append(gs, e); g_string_append_c(gs, ' ');
    if (cats) { char *c = fold_str(cats); g_string_append(gs, c); g_free(c); }
    /* Keywords= in English and in the user language (get_string only
     * gives the untranslated value), GenericName localized */
    if (G_IS_DESKTOP_APP_INFO(info)) {
        GDesktopAppInfo *di = G_DESKTOP_APP_INFO(info);
        char *kw = g_desktop_app_info_get_string(di, "Keywords");
        if (kw) { char *k = fold_str(kw); g_string_append_c(gs, ' '); g_string_append(gs, k); g_free(k); }
        g_free(kw);
        const char * const *lk = g_desktop_app_info_get_keywords(di);
        for (int i = 0; lk && lk[i]; i++) {
            char *k = fold_str(lk[i]);
            g_string_append_c(gs, ' ');
            g_string_append(gs, k);
            g_free(k);
        }
        const char *gn = g_desktop_app_info_get_generic_name(di);
        if (gn) { char *k = fold_str(gn); g_string_append_c(gs, ' '); g_string_append(gs, k); g_free(k); }
    }
    g_free(n); g_free(d); g_free(e);
    return g_string_free(gs, FALSE);
}

static void cocon_app_free(CoconApp *a) {
    if (!a) return;
    g_clear_object(&a->info);
    g_clear_object(&a->icon);
    if (a->tile) g_object_unref(a->tile); /* our ref (remove/re-attach) */
    g_free(a->name); g_free(a->comment); g_free(a->folded); g_free(a->cats);
    g_free(a);
}

/* Load all visible apps from .desktop files. */
static void load_apps(void) {
    g_apps = g_ptr_array_new_with_free_func((GDestroyNotify)cocon_app_free);
    GList *all = g_app_info_get_all(), *l;
    for (l = all; l; l = l->next) {
        GAppInfo *info = l->data;
        if (!G_IS_DESKTOP_APP_INFO(info)) { g_object_unref(info); continue; }
        GDesktopAppInfo *dinfo = G_DESKTOP_APP_INFO(info);
        if (g_desktop_app_info_get_nodisplay(dinfo)) { g_object_unref(info); continue; }
        if (!g_app_info_should_show(info)) { g_object_unref(info); continue; }
        const char *id = g_app_info_get_id(info);
        if (!id) { g_object_unref(info); continue; }

        CoconApp *a = g_new0(CoconApp, 1);
        a->info = info; /* keep the list's ref */
        a->name = g_strdup(g_app_info_get_name(info));
        const char *c = g_app_info_get_description(info);
        a->comment = g_strdup(c ? c : "");
        a->cats = g_strdup(g_desktop_app_info_get_categories(dinfo));
        a->folded = build_folded(info, a->cats);
        a->icon = g_app_info_get_icon(info);
        if (a->icon) g_object_ref(a->icon);
        g_ptr_array_add(g_apps, a);
    }
    g_list_free(all);
}

/* plain comparator (defined outside macros for clean -Wall) */
static gint app_cmp(gconstpointer p1, gconstpointer p2) {
    const CoconApp *a = *(CoconApp *const *)p1, *b = *(CoconApp *const *)p2;
    char *fa = g_utf8_casefold(a->name, -1), *fb = g_utf8_casefold(b->name, -1);
    gint r = g_utf8_collate(fa, fb);
    g_free(fa); g_free(fb);
    return r;
}

/* ---------- favorites (shared file with cocon-dock) ---------- */

static char *fav_path(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "favorites", NULL);
}

/* Reload the set from the user file, else /etc/xdg/cocon/favorites (the
 * flavor's or the admin's, no package ships it), else the package default
 * /usr/share/cocon/favorites (cocon-dock). None = built-in defaults. */
static void fav_reload(void) {
    static const char *defs[] = {
        "tazterm.desktop", "cocon-files.desktop", "firefox-official.desktop",
        "toile.desktop", "tazhelper.desktop", "filature-report.desktop", NULL
    };
    if (!g_favs)
        g_favs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    else
        g_hash_table_remove_all(g_favs);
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
    if (!ok) {
        for (int i = 0; defs[i]; i++)
            g_hash_table_add(g_favs, g_strdup(defs[i]));
        return;
    }
    char **lines = g_strsplit(c, "\n", -1);
    g_free(c);
    for (int i = 0; lines[i]; i++) {
        g_strstrip(lines[i]);
        if (!lines[i][0] || lines[i][0] == '#') continue;
        char *base = g_path_get_basename(lines[i]);
        if (g_str_has_suffix(base, ".desktop"))
            g_hash_table_add(g_favs, base);
        else
            g_free(base);
    }
    g_strfreev(lines);
}

static void fav_write(void) {
    char *p = fav_path();
    char *dir = g_path_get_dirname(p);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GList *keys = g_list_sort(g_hash_table_get_keys(g_favs),
        (GCompareFunc)strcmp);
    GString *gs = g_string_new(NULL);
    for (GList *l = keys; l; l = l->next)
        g_string_append_printf(gs, "%s\n", (char *)l->data);
    g_list_free(keys);
    g_file_set_contents(p, gs->str, -1, NULL);
    g_string_free(gs, TRUE);
    g_free(p);
}

static gboolean fav_has(const char *id) {
    return id && g_favs && g_hash_table_contains(g_favs, id);
}

static void fav_add(const char *id) {
    if (!fav_has(id)) {
        g_hash_table_add(g_favs, g_strdup(id));
        fav_write(); /* the monitors (here + dock) rebuild on change */
    }
}

static void fav_remove(const char *id) {
    if (fav_has(id)) {
        g_hash_table_remove(g_favs, id);
        fav_write();
    }
}

static void refilter(void); /* defined with the grid, below */

static void on_fav_changed(GFileMonitor *m, GFile *f, GFile *o,
        GFileMonitorEvent e, gpointer u) {
    (void)m; (void)f; (void)o; (void)u;
    if (e == G_FILE_MONITOR_EVENT_CHANGED ||
        e == G_FILE_MONITOR_EVENT_CREATED ||
        e == G_FILE_MONITOR_EVENT_DELETED ||
        e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT) {
        fav_reload();
        refilter();
    }
}

static void fav_watch(void) {
    char *fp = fav_path();
    GFile *f = g_file_new_for_path(fp);
    g_fav_mon = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
    if (g_fav_mon)
        g_signal_connect(g_fav_mon, "changed", G_CALLBACK(on_fav_changed), NULL);
    g_object_unref(f);
    g_free(fp);
    char *dp = g_build_filename(g_get_user_config_dir(), "cocon", NULL);
    GFile *d = g_file_new_for_path(dp);
    g_free(dp);
    g_fav_dirmon = g_file_monitor_directory(d, G_FILE_MONITOR_NONE, NULL, NULL);
    if (g_fav_dirmon)
        g_signal_connect(g_fav_dirmon, "changed", G_CALLBACK(on_fav_changed), NULL);
    g_object_unref(d);
}

/* ---------- show / hide / toggle ---------- */

static gboolean show_sync(gpointer u); /* defined with the grid, below */
static void reload_apps(void);
static void select_tile(int n);

static void dash_hide(void) {
    if (g_win && gtk_widget_is_visible(g_win))
        gtk_widget_hide(g_win);
}

/* The window takes the size of the monitor under the pointer before it
 * is shown, so its first layout is the fullscreen one. Otherwise GTK lays
 * the grid out at the last or default size (800x600: fewer columns),
 * paints it, and the tiles jump once Openbox has made it fullscreen. */
static void size_to_monitor(void) {
    GdkDisplay *dpy = gtk_widget_get_display(g_win);
    GdkSeat *seat = gdk_display_get_default_seat(dpy);
    int x = 0, y = 0;
    if (seat)
        gdk_device_get_position(gdk_seat_get_pointer(seat), NULL, &x, &y);
    GdkMonitor *mon = gdk_display_get_monitor_at_point(dpy, x, y);
    if (!mon)
        return;
    GdkRectangle g;
    gdk_monitor_get_geometry(mon, &g);
    gtk_window_move(GTK_WINDOW(g_win), g.x, g.y);
    gtk_window_resize(GTK_WINDOW(g_win), g.width, g.height);
}

static void dash_show(void) {
    /* GNOME-style search reset on every open */
    if (g_apps_dirty) { reload_apps(); refilter(); }
    if (g_search) gtk_entry_set_text(GTK_ENTRY(g_search), "");
    select_tile(0); /* no signal when the field was already empty */
    if (!gtk_widget_is_visible(g_win)) {
        size_to_monitor();
        gtk_window_fullscreen(GTK_WINDOW(g_win));
        /* show allocates at the monitor size: set the columns now, before
         * the first frame is drawn (not inside size-allocate, see
         * sync_cols) */
        gtk_widget_show_all(g_win);
        show_sync(NULL);
        gtk_window_present(GTK_WINDOW(g_win));
        /* catch-up, in case the window manager gave another size */
        g_idle_add(show_sync, NULL);
        g_timeout_add(300, show_sync, NULL);
    }
    if (g_search) gtk_widget_grab_focus(g_search);
}

static void dash_toggle(void) {
    if (g_win && gtk_widget_is_visible(g_win)) dash_hide();
    else dash_show();
}

/* thread-safe callback from the X11 thread */
static gboolean toggle_in_main(gpointer u) {
    (void)u;
    dash_toggle();
    return G_SOURCE_REMOVE;
}

/* ---------- launching ---------- */

static void launch_error(const char *name, GError *err) {
    g_warning("cocon-dash: failed to launch '%s': %s", name,
        err ? err->message : "?");
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(g_win),
        GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
        _("Unable to launch '%s':\n%s"), name, err ? err->message : "?");
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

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

static void launch_info(GAppInfo *info) {
    GError *err = NULL;
    if (launch_su(info, &err)) {
        if (err) {
            launch_error(g_app_info_get_name(info), err);
            g_clear_error(&err);
        } else {
            dash_hide();
        }
        return;
    }
    GdkAppLaunchContext *ctx = gdk_display_get_app_launch_context(
        gtk_widget_get_display(g_win));
    /* our NO_AT_BRIDGE (see main) is for us only, not for launched apps */
    g_app_launch_context_unsetenv(G_APP_LAUNCH_CONTEXT(ctx), "NO_AT_BRIDGE");
    if (!g_app_info_launch(info, NULL, G_APP_LAUNCH_CONTEXT(ctx), &err)) {
        launch_error(g_app_info_get_name(info), err);
        g_clear_error(&err);
    } else {
        dash_hide();
    }
    g_object_unref(ctx);
}

static void launch_app(CoconApp *a) {
    launch_info(a->info);
}

/* Open spk-gui on a search term. spk-gui.desktop has no field code to pass
 * it, so spawn `spk-gui <term>` directly, as the user: browsing needs no
 * root (spk-gui offers its own relaunch through tazbox su), and argv
 * without a shell keeps the typed text out of any command line. */
/* Search text for spk-gui, caller frees ("" = nothing to search).
 * Leading dashes dropped: spk-gui would take the term for an option. */
static char *pkg_term(void) {
    const char *q = g_search ? gtk_entry_get_text(GTK_ENTRY(g_search)) : "";
    while (*q == '-' || g_ascii_isspace(*q)) q++;
    return g_strstrip(g_strdup(q));
}

static void search_packages(const char *term) {
    GError *err = NULL;
    char *argv[] = { "spk-gui", (char *)term, NULL };
    char **env = g_environ_unsetenv(g_get_environ(), "NO_AT_BRIDGE");
    if (!g_spawn_async(NULL, argv, env, G_SPAWN_SEARCH_PATH, NULL, NULL,
            NULL, &err)) {
        launch_error("spk-gui", err);
        g_clear_error(&err);
    } else {
        dash_hide();
    }
    g_strfreev(env);
}

static void on_tile_clicked(GtkButton *b, gpointer u) {
    launch_app((CoconApp *)u);
    (void)b;
}

/* Right-click a tile: add/remove favorites (shared with cocon-dock). */
static void on_fav_activate(GtkMenuItem *item, gpointer u) {
    (void)item;
    CoconApp *a = (CoconApp *)u;
    const char *id = g_app_info_get_id(a->info);
    if (!id) return;
    if (fav_has(id)) fav_remove(id);
    else fav_add(id);
}

static gboolean on_tile_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    if (e->type != GDK_BUTTON_PRESS || e->button != 3) return FALSE;
    CoconApp *a = (CoconApp *)u;
    const char *id = g_app_info_get_id(a->info);
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *item = gtk_menu_item_new_with_label(
        fav_has(id) ? _("Remove from favorites") : _("Add to favorites"));
    g_signal_connect(item, "activate", G_CALLBACK(on_fav_activate), a);
    gtk_container_add(GTK_CONTAINER(menu), item);
    gtk_widget_show_all(menu);
    /* One-shot menu: destroy it once dismissed (chosen or cancelled). */
    g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)e);
    if (g_search) gtk_widget_grab_focus(g_search);
    return TRUE;
}

/* Drag a tile onto the dock: desktop-id as plain text. */
static void on_tile_drag_data(GtkWidget *w, GdkDragContext *ctx,
        GtkSelectionData *sel, guint info, guint time, gpointer u) {
    (void)w; (void)ctx; (void)info; (void)time;
    CoconApp *a = (CoconApp *)u;
    const char *id = g_app_info_get_id(a->info);
    if (id) gtk_selection_data_set_text(sel, id, -1);
}

/* ---------- filtering ---------- */

static gboolean app_match_cat(CoconApp *a) {
    if (!g_cat) return TRUE;
    if (!strcmp(g_cat, FAV_KEY)) {
        const char *id = g_app_info_get_id(a->info);
        return fav_has(id);
    }
    if (!a->cats) return (strcmp(g_cat, "Utility") == 0); /* no category -> accessories */
    return strstr(a->cats, g_cat) != NULL;
}

/* Model test: does the app pass the current filters (category + words)?
 * Used by the grid rebuild, the counter and "Enter".
 * Touches no widget: no visibility issue. */
static gboolean app_matches(CoconApp *a) {
    if (!app_match_cat(a)) return FALSE;
    if (g_words) {
        for (int w = 0; g_words[w]; w++) {
            if (!g_words[w][0]) continue;
            if (!strstr(a->folded, g_words[w])) return FALSE;
        }
    }
    return TRUE;
}

#define TILE_W 128      /* tile: fixed size, never stretched */
#define TILE_H 120
#define TILE_STRIDE 136 /* TILE_W + column spacing */

/* GtkGrid grid: tiles keep their fixed size and the grid is
 * rebuilt on every filter (row by row, no gaps). A FlowBox
 * justifies every row to full width -> stretched tiles when
 * few apps match, hence this choice. */
static int g_cols = 6; /* recomputed from real width, see sync_cols */
static GtkWidget *g_scroll = NULL; /* scrolled viewport, used to measure width */
static void rebuild_grid(void); /* defined just below */

/* NEVER rebuild during size-allocate: mutating the container mid-
 * allocation freezes the layout (wedged, non-deterministic state). Measure
 * only here; rebuilds go through refilter() or show_sync(), off-cycle. */
static void sync_cols(void) {
    if (!g_scroll || !gtk_widget_get_mapped(g_scroll)) return;
    int w = gtk_widget_get_allocated_width(g_scroll);
    if (w < 200) return; /* not allocated yet */
    int cols = CLAMP(w / TILE_STRIDE, 1, 12);
    if (cols != g_cols) {
        if (getenv("COCON_DASH_DEBUG"))
            g_printerr("cocon-dash-debug: cols %d -> %d (scroll %dpx)\n",
                g_cols, cols, w);
        g_cols = cols;
    }
}

/* Post-show catch-up (idle + timeout): guarantees full width from the
 * 1st display, whatever the Openbox map/fullscreen order. */
static gboolean show_sync(gpointer u) {
    (void)u;
    if (!g_win || !gtk_widget_is_visible(g_win)) return G_SOURCE_REMOVE;
    int before = g_cols;
    sync_cols();
    if (g_cols != before) rebuild_grid();
    return G_SOURCE_REMOVE;
}

static void rebuild_grid(void) {
    if (!g_grid || g_cols < 1) return;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_grid));
    for (GList *l = kids; l; l = l->next)
        gtk_container_remove(GTK_CONTAINER(g_grid), GTK_WIDGET(l->data));
    g_list_free(kids);
    int n = 0;
    for (guint i = 0; i < g_apps->len; i++) {
        CoconApp *a = g_apps->pdata[i];
        if (!app_matches(a)) continue;
        gtk_grid_attach(GTK_GRID(g_grid), a->tile, n % g_cols, n / g_cols, 1, 1);
        n++;
    }
}

/* The matching app number n, NULL past the last one. */
static CoconApp *app_nth(int n) {
    for (guint i = 0; i < g_apps->len; i++)
        if (app_matches(g_apps->pdata[i]) && n-- == 0) return g_apps->pdata[i];
    return NULL;
}

/* Select the tile number n, the one Enter opens. */
static void select_tile(int n) {
    g_sel = n;
    CoconApp *sel = app_nth(n);
    for (guint i = 0; i < g_apps->len; i++) {
        CoconApp *a = g_apps->pdata[i];
        if (!a->tile) continue;
        GtkStyleContext *c = gtk_widget_get_style_context(a->tile);
        if (a == sel) gtk_style_context_add_class(c, "selected");
        else gtk_style_context_remove_class(c, "selected");
    }
    if (!g_scroll) return;
    GtkAdjustment *v =
        gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(g_scroll));
    if (n == 0) {
        gtk_adjustment_set_value(v, 0); /* tiles may not be allocated yet */
    } else if (sel) {
        GtkAllocation al;
        gtk_widget_get_allocation(sel->tile, &al);
        gtk_adjustment_clamp_page(v, al.y, al.y + al.height);
    }
}

static void refilter(void) {
    const char *q = g_search ? gtk_entry_get_text(GTK_ENTRY(g_search)) : "";
    char *fq = fold_str(q);
    /* split the query into words: all must match (AND logic) */
    g_strfreev(g_words);
    g_words = g_strsplit_set(fq, " \t", -1);
    g_free(fq);
    sync_cols(); /* real width if mapped, else keep g_cols */

    int visible = 0;
    for (guint i = 0; i < g_apps->len; i++)
        if (app_matches(g_apps->pdata[i])) visible++;

    rebuild_grid(); /* re-attach matching tiles, fixed size */
    select_tile(0);

    char *txt = g_strdup_printf(
        ngettext("%d application", "%d applications", visible), visible);
    if (g_count) gtk_label_set_text(GTK_LABEL(g_count), txt);
    g_free(txt);

    /* nothing found: offer the package manager instead of an empty grid */
    if (g_pkg_search) {
        char *t = pkg_term();
        if (!visible && t[0]) {
            char *l = g_strdup_printf(_("Search \"%s\" in packages…"), t);
            gtk_label_set_text(GTK_LABEL(g_pkg_label), l);
            g_free(l);
            gtk_widget_show(g_pkg_search);
        } else {
            gtk_widget_hide(g_pkg_search);
        }
        g_free(t);
    }
}

static void on_search_changed(GtkSearchEntry *e, gpointer u) {
    (void)e; (void)u;
    refilter();
}

static void on_pkg_search_clicked(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    char *t = pkg_term();
    if (t[0]) search_packages(t);
    g_free(t);
}

/* Enter: launch the selected app (the 1st one until an arrow key moves),
 * or search the packages when no app matches. */
static void on_search_activate(GtkEntry *e, gpointer u) {
    (void)e; (void)u;
    CoconApp *a = app_nth(g_sel);
    if (a) { launch_app(a); return; }
    if (g_pkg_search && gtk_widget_get_visible(g_pkg_search))
        on_pkg_search_clicked(NULL, NULL);
}

static void on_top_clicked(GtkButton *b, gpointer u) {
    (void)b;
    launch_info(G_APP_INFO(u));
}

/* Flat icon-only launcher for the top bar, NULL if the .desktop is missing.
 * icon NULL = the app's own icon. */
static GtkWidget *top_button(const char *desktop_id, const char *icon,
        const char *tip) {
    GDesktopAppInfo *ai = g_desktop_app_info_new(desktop_id);
    if (!ai) return NULL;
    GtkWidget *b = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    GIcon *gi = g_app_info_get_icon(G_APP_INFO(ai));
    GtkWidget *img = (icon || !gi)
        ? gtk_image_new_from_icon_name(icon ? icon : "application-x-executable",
            GTK_ICON_SIZE_DND)
        : gtk_image_new_from_gicon(gi, GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 24);
    gtk_container_add(GTK_CONTAINER(b), img);
    gtk_widget_set_tooltip_text(b, tip);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    /* a click must not steal focus from the search field */
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "top");
    /* ai lives as long as the button */
    g_object_set_data_full(G_OBJECT(b), "appinfo", ai, g_object_unref);
    g_signal_connect(b, "clicked", G_CALLBACK(on_top_clicked), ai);
    return b;
}

static void on_preedit(GtkEntry *e, const char *text, gpointer u) {
    (void)e; (void)u;
    g_preedit = text && text[0];
}

/* Arrow keys move the selection, the focus stays in the search field.
 * Left and Right still move the text cursor when it is not at the end.
 * TRUE = key used. */
static gboolean select_key(GtkEntry *e, guint key) {
    int n = 0, to = g_sel;
    for (guint i = 0; i < g_apps->len; i++)
        if (app_matches(g_apps->pdata[i])) n++;
    gboolean at_end = gtk_editable_get_position(GTK_EDITABLE(e))
        == gtk_entry_get_text_length(e);
    switch (key) {
    case GDK_KEY_Down: case GDK_KEY_KP_Down:
        /* a shorter last row: its last tile */
        if (g_sel / g_cols < (n - 1) / g_cols) to = MIN(g_sel + g_cols, n - 1);
        break;
    case GDK_KEY_Up: case GDK_KEY_KP_Up:
        if (g_sel >= g_cols) to = g_sel - g_cols;
        break;
    case GDK_KEY_Right: case GDK_KEY_KP_Right:
        if (!at_end) return FALSE;
        if (g_sel < n - 1) to = g_sel + 1;
        break;
    case GDK_KEY_Left: case GDK_KEY_KP_Left:
        if (!at_end || g_sel == 0) return FALSE;
        to = g_sel - 1;
        break;
    default:
        return FALSE;
    }
    if (to != g_sel) select_tile(to);
    return TRUE;
}

/* Return/KP_Enter caught closest to the field: GtkSearchEntry's
 * "activate" signal is not always enough (focus, IM, theme). */
static gboolean on_search_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)u;
    if (e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter) {
        on_search_activate(GTK_ENTRY(w), NULL);
        return TRUE;
    }
    if (!g_preedit && !(e->state & gtk_accelerator_get_default_mod_mask()))
        return select_key(GTK_ENTRY(w), e->keyval);
    return FALSE;
}

static void on_cat_clicked(GtkToggleButton *b, gpointer u) {
    if (!gtk_toggle_button_get_active(b)) return; /* radio group */
    g_free(g_cat);
    g_cat = g_strdup((const char *)u); /* NULL = All */
    refilter();
    /* click stole focus: give it back to the field for typing + Enter */
    if (g_search) gtk_widget_grab_focus(g_search);
}

static gboolean on_win_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w; (void)u;
    if (e->keyval == GDK_KEY_Escape) { dash_hide(); return TRUE; }
    /* lone Super seen by GTK: toggle too, but only without the daemon
     * (its XRecord observer already handles the release; with no grab the
     * focused window sees the same press and would toggle twice) */
    if (!g_daemon && (e->keyval == GDK_KEY_Super_L || e->keyval == GDK_KEY_Super_R)) {
        dash_toggle();
        return TRUE;
    }
    return FALSE;
}

/* Background = not a button (tile, category, top), not the search,
 * not the scrollbar. */
static gboolean on_background(GtkWidget *w, GdkEvent *e) {
    GtkWidget *t = gtk_get_event_widget(e);
    for (GtkWidget *p = t; p && p != w; p = gtk_widget_get_parent(p))
        if (GTK_IS_BUTTON(p) || GTK_IS_SCROLLBAR(p) || p == g_search)
            return FALSE;
    return TRUE;
}

static gboolean g_bg_press = FALSE;

/* Click on background: close on RELEASE, both halves eaten. Hiding on
 * press let the release fall through to the lxpanel launcher under the
 * pointer, which opened the dash again (open/close loop). */
static gboolean on_win_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)u;
    if (e->type != GDK_BUTTON_PRESS) return FALSE;
    g_bg_press = on_background(w, (GdkEvent *)e);
    return g_bg_press;
}

static gboolean on_win_release(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)u;
    if (!g_bg_press) return FALSE;
    g_bg_press = FALSE;
    if (on_background(w, (GdkEvent *)e)) dash_hide();
    return TRUE;
}

#define TILE_ICON 48 /* normalized icons: all exactly 48x48 */

/* Normalize any pixbuf to 48x48: scale (keep ratio)
 * + center on transparent background. Without this, icons of mixed
 * origins (theme, PNG, XPM…) render at different sizes in the grid. */
static GdkPixbuf *icon_normalized(GdkPixbuf *src) {
    if (!src) return NULL;
    int w = gdk_pixbuf_get_width(src), h = gdk_pixbuf_get_height(src);
    if (w <= 0 || h <= 0) return NULL;
    double s = (double)TILE_ICON / (w > h ? w : h);
    int nw = MAX(1, (int)(w * s + 0.5)), nh = MAX(1, (int)(h * s + 0.5));
    GdkPixbuf *dst = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8,
        TILE_ICON, TILE_ICON);
    gdk_pixbuf_fill(dst, 0x00000000);
    GdkPixbuf *sc = (nw == w && nh == h) ? g_object_ref(src)
        : gdk_pixbuf_scale_simple(src, nw, nh, GDK_INTERP_BILINEAR);
    if (sc) {
        gdk_pixbuf_copy_area(sc, 0, 0, nw, nh, dst,
            (TILE_ICON - nw) / 2, (TILE_ICON - nh) / 2);
        g_object_unref(sc);
    }
    return dst;
}

/* Korean wraps at spaces, but Pango 1.42 breaks between any two Hangul
 * syllables, so a name can split in the middle of a word ("편/집기").
 * Glue Hangul to its neighbours with U+2060 WORD JOINER, as in
 * cocon-welcome. Other scripts are left as they are. */
static gboolean is_hangul(gunichar c) {
    return (c >= 0xAC00 && c <= 0xD7A3)     /* syllables */
        || (c >= 0x1100 && c <= 0x11FF)     /* jamo */
        || (c >= 0x3130 && c <= 0x318F);    /* compatibility jamo */
}

static char *keep_words(const char *s) {
    GString *out = g_string_sized_new(strlen(s) + 16);
    gunichar prev = 0;
    for (const char *p = s; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (prev && !g_unichar_isspace(prev) && !g_unichar_isspace(c)
                && (is_hangul(prev) || is_hangul(c)))
            g_string_append_unichar(out, 0x2060);
        g_string_append_unichar(out, c);
        prev = c;
    }
    return g_string_free(out, FALSE);
}

static GtkWidget *make_tile(CoconApp *a) {
    GtkWidget *btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_size_request(btn, TILE_W, TILE_H);
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(v), 8);
    GtkWidget *img = gtk_image_new();
    gtk_widget_set_size_request(img, TILE_ICON, TILE_ICON);
    gtk_widget_set_halign(img, GTK_ALIGN_CENTER);
    /* load raw (theme / file / fallback) then normalize to 48x48 */
    GdkPixbuf *raw = NULL;
    GtkIconTheme *th = gtk_icon_theme_get_default();
    if (a->icon) {
        if (G_IS_THEMED_ICON(a->icon)) {
            const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(a->icon));
            GtkIconInfo *ii = names ? gtk_icon_theme_choose_icon(th,
                (const char **)names, TILE_ICON, 0) : NULL;
            if (ii) { raw = gtk_icon_info_load_icon(ii, NULL); g_object_unref(ii); }
        } else if (G_IS_FILE_ICON(a->icon)) {
            GFile *f = g_file_icon_get_file(G_FILE_ICON(a->icon));
            char *p = g_file_get_path(f);
            if (p) { raw = gdk_pixbuf_new_from_file(p, NULL); g_free(p); }
        }
    }
    if (!raw) /* uniform fallback, normalized too */
        raw = gtk_icon_theme_load_icon(th, "application-x-executable",
            TILE_ICON, 0, NULL);
    GdkPixbuf *norm = icon_normalized(raw);
    if (norm) {
        gtk_image_set_from_pixbuf(GTK_IMAGE(img), norm);
    } else {
        gtk_image_set_from_icon_name(GTK_IMAGE(img),
            "application-x-executable", GTK_ICON_SIZE_DIALOG);
        gtk_image_set_pixel_size(GTK_IMAGE(img), TILE_ICON);
    }
    if (raw) g_object_unref(raw);
    char *kname = keep_words(a->name);
    GtkWidget *lab = gtk_label_new(kname);
    g_free(kname);
    /* Two lines, then ellipsis: ellipsize + wrap without set_lines()
     * gives a single line in GTK3 ("Configuration d'..."). */
    gtk_label_set_ellipsize(GTK_LABEL(lab), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lab), 14);
    gtk_label_set_line_wrap(GTK_LABEL(lab), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(lab), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_lines(GTK_LABEL(lab), 2);
    gtk_label_set_justify(GTK_LABEL(lab), GTK_JUSTIFY_CENTER);
    gtk_box_pack_start(GTK_BOX(v), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), lab, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(btn), v);
    gtk_widget_set_tooltip_text(btn, a->comment[0] ? a->comment : a->name);
    /* no keyboard focus on tiles: typing stays in search,
     * mouse still clicks. Avoids "typing into the void". */
    gtk_widget_set_can_focus(btn, FALSE);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_tile_clicked), a);
    g_signal_connect(btn, "button-press-event", G_CALLBACK(on_tile_press), a);
    static const GtkTargetEntry drag_targets[] = { { "text/plain", 0, 0 } };
    gtk_drag_source_set(btn, GDK_BUTTON1_MASK, drag_targets, 1, GDK_ACTION_COPY);
    /* drag the app icon, not GTK's default blank square */
    if (norm) {
        gtk_drag_source_set_icon_pixbuf(btn, norm);
        g_object_unref(norm);
    }
    g_signal_connect(btn, "drag-data-get", G_CALLBACK(on_tile_drag_data), a);
    return btn;
}

/* One tile per app, our ref: survives remove/re-attach by rebuild_grid(). */
static void make_tiles(void) {
    for (guint i = 0; i < g_apps->len; i++) {
        CoconApp *a = g_apps->pdata[i];
        a->tile = make_tile(a);
        g_object_ref_sink(a->tile);
        gtk_style_context_add_class(gtk_widget_get_style_context(a->tile), "tile");
        /* visible now: show_all(g_win) only reaches tiles attached at that
         * moment, a tile filtered out then would come back as a blank cell */
        gtk_widget_show_all(a->tile);
    }
}

/* Installed apps changed (spk-add/spk-rm): the daemon outlives them, so
 * re-read the .desktop list. Lazy, on next show: a package pulling many
 * deps fires several "changed", only one reload. */
static void on_apps_changed(GAppInfoMonitor *m, gpointer u) {
    (void)m; (void)u;
    g_apps_dirty = TRUE;
}

static void reload_apps(void) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_grid));
    for (GList *l = kids; l; l = l->next)
        gtk_container_remove(GTK_CONTAINER(g_grid), GTK_WIDGET(l->data));
    g_list_free(kids);
    g_ptr_array_free(g_apps, TRUE);
    load_apps();
    g_ptr_array_sort(g_apps, app_cmp);
    make_tiles();
    g_apps_dirty = FALSE;
    if (getenv("COCON_DASH_DEBUG"))
        g_printerr("cocon-dash-debug: apps changed, %u apps reloaded\n",
            g_apps->len);
}

/* Overlay colors follow the GTK theme: cocon-ctrl's dark/light switch
 * only changes gtk-theme-name (xsettings). SliTaz themes name their
 * colors bg_color/fg_color, Adwaita theme_bg_color/theme_fg_color. */
static GtkCssProvider *g_theme_css;

static void theme_rgba(GtkStyleContext *ctx, const char *name,
                       const char *def, GdkRGBA *c) {
    char *n = g_strconcat("theme_", name, NULL);
    if (!gtk_style_context_lookup_color(ctx, n, c)
        && !gtk_style_context_lookup_color(ctx, name, c))
        gdk_rgba_parse(c, def);
    g_free(n);
}

static gboolean dash_theme_css(gpointer data) {
    (void)data;
    GtkStyleContext *ctx = gtk_widget_get_style_context(g_win);
    GdkRGBA bg, fg;
    theme_rgba(ctx, "bg_color", "#14161a", &bg);
    theme_rgba(ctx, "fg_color", "#eeeeee", &fg);
    int br = bg.red * 255, bgr = bg.green * 255, bb = bg.blue * 255;
    int r = fg.red * 255, g = fg.green * 255, b = fg.blue * 255;
    char *css = g_strdup_printf(
        "#cocon-dash { background: rgba(%d,%d,%d,0.96); }"
        "#cocon-dash button.tile, #cocon-dash button.tile label,"
        " #cocon-dash button.pkg-search label, #cocon-dash .cat:checked"
        " { color: rgb(%d,%d,%d); }"
        "#cocon-dash .cat, #cocon-dash button.top { color: rgba(%d,%d,%d,0.8); }"
        "#cocon-dash button.tile:hover, #cocon-dash button.top:hover,"
        " #cocon-dash button.tile.selected,"
        " #cocon-dash button.pkg-search:hover { background: rgba(%d,%d,%d,0.12); }"
        "#cocon-dash .cat:checked { background: rgba(%d,%d,%d,0.16); }",
        br, bgr, bb, r, g, b, r, g, b, r, g, b, r, g, b);
    gtk_css_provider_load_from_data(g_theme_css, css, -1, NULL);
    g_free(css);
    return G_SOURCE_REMOVE;
}

/* the new theme is loaded when the setting changes: read it once idle */
static void on_theme_changed(GObject *o, GParamSpec *p, gpointer data) {
    (void)o; (void)p; (void)data;
    g_idle_add(dash_theme_css, NULL);
}

static void build_ui(void) {
    g_win = gtk_application_window_new(g_app);
    gtk_window_set_title(GTK_WINDOW(g_win), "Cocon Dash");
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "cocon-dash");
    gtk_window_set_decorated(GTK_WINDOW(g_win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(g_win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(g_win), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(g_win), TRUE);
    gtk_window_stick(GTK_WINDOW(g_win));
    /* Fullscreen overlay: NORMAL (Openbox honors fullscreen on it,
     * unlike SPLASHSCREEN which it treats as a centered floating window),
     * undecorated, off taskbar, always on top, sticky. */
    gtk_window_set_type_hint(GTK_WINDOW(g_win), GDK_WINDOW_TYPE_HINT_NORMAL);
    gtk_window_set_default_size(GTK_WINDOW(g_win), 800, 600);
    gtk_window_fullscreen(GTK_WINDOW(g_win));

    /* GNOME-overview style, lightweight (embedded CSS); the colors are in
     * dash_theme_css() */
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "#cocon-dash entry { font-size: 18px; padding: 10px 16px; border-radius: 24px; }"
        /* themes color the border on :focus only: keep the accent always on */
        "#cocon-dash entry, #cocon-dash entry:backdrop { border-color: @selected_bg_color; }"
        /* the magnifier (image.left) stuck to the text: pad both sides */
        "#cocon-dash entry image.left { margin-left: 6px; margin-right: 8px; }"
        "#cocon-dash button.tile { border-radius: 12px; }"
        "#cocon-dash button.tile label { font-size: 12px; }"
        "#cocon-dash button.tile.selected { box-shadow: inset 0 0 0 2px @selected_bg_color; }"
        "#cocon-dash .cat { padding: 8px 14px; border-radius: 8px; }"
        "#cocon-dash button.top { border-radius: 20px; padding: 8px; }"
        "#cocon-dash button.pkg-search { border-radius: 8px; padding: 8px 16px; }"
        "#cocon-dash button.pkg-search label { font-size: 14px; }"
        "#cocon-dash .hint { color: #888; font-size: 11px; }"
        "#cocon-dash .count { color: #888; font-size: 11px; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gtk_widget_set_name(g_win, "cocon-dash");
    g_theme_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(g_theme_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    dash_theme_css(NULL);
    g_signal_connect(gtk_settings_get_default(), "notify::gtk-theme-name",
        G_CALLBACK(on_theme_changed), NULL);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 24);
    gtk_container_add(GTK_CONTAINER(g_win), vbox);

    /* centered search bar, top buttons on the right; a spacer of the
     * same width (size group) on the left keeps the search centered */
    GtkWidget *center = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(vbox), center, FALSE, FALSE, 10);
    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(center), spacer, FALSE, FALSE, 0);
    g_search = gtk_search_entry_new();
    gtk_widget_set_size_request(g_search, 480, -1);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_search),
        _("Type to search for an application…"));
    gtk_box_pack_start(GTK_BOX(center), g_search, TRUE, TRUE, 0);
    GtkWidget *tops = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_pack_start(GTK_BOX(center), tops, FALSE, FALSE, 0);
    GtkSizeGroup *sg = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    gtk_size_group_add_widget(sg, spacer);
    gtk_size_group_add_widget(sg, tops);
    g_object_unref(sg);
    GtkWidget *pkg = top_button("spk-gui.desktop", NULL, _("Packages"));
    if (pkg) {
        gtk_box_pack_start(GTK_BOX(tops), pkg, FALSE, FALSE, 0);
        g_pkg_info = g_object_get_data(G_OBJECT(pkg), "appinfo");
    }
    /* cocon-logout without argument: log out / restart / shut down
     * choice, then its own confirmation */
    GtkWidget *quit = top_button("cocon-logout.desktop", "cocon-shutdown",
        _("Log out, restart or shut down"));
    if (quit) gtk_box_pack_start(GTK_BOX(tops), quit, FALSE, FALSE, 0);
    g_signal_connect(g_search, "search-changed", G_CALLBACK(on_search_changed), NULL);
    g_signal_connect(g_search, "activate", G_CALLBACK(on_search_activate), NULL);
    g_signal_connect(g_search, "key-press-event", G_CALLBACK(on_search_key), NULL);
    g_signal_connect(g_search, "preedit-changed", G_CALLBACK(on_preedit), NULL);

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_pack_start(GTK_BOX(vbox), hbox, TRUE, TRUE, 0);

    /* category sidebar */
    g_sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_size_request(g_sidebar, 170, -1);
    gtk_box_pack_start(GTK_BOX(hbox), g_sidebar, FALSE, FALSE, 0);
    GtkRadioButton *group = NULL;
    for (int i = 0; CATS[i][1]; i++) {
        GtkWidget *r = gtk_radio_button_new_with_label(
            group ? gtk_radio_button_get_group(group) : NULL, _(CATS[i][1]));
        group = GTK_RADIO_BUTTON(r);
        gtk_button_set_relief(GTK_BUTTON(r), GTK_RELIEF_NONE);
        gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(r), FALSE);
        /* a click must not steal focus from the search field */
        gtk_widget_set_focus_on_click(r, FALSE);
        gtk_style_context_add_class(gtk_widget_get_style_context(r), "cat");
        gtk_box_pack_start(GTK_BOX(g_sidebar), r, FALSE, FALSE, 0);
        g_signal_connect(r, "toggled", G_CALLBACK(on_cat_clicked), (gpointer)CATS[i][0]);
        if (i == 0) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(r), TRUE);
    }

    /* app grid: fixed GtkGrid, never stretched, left-aligned.
     * Columns = real width (sync_cols), never during size-allocate. */
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    g_scroll = scroll;
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_box_pack_start(GTK_BOX(hbox), scroll, TRUE, TRUE, 0);
    GtkWidget *gridbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(scroll), gridbox);
    g_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g_grid), TILE_STRIDE - TILE_W);
    gtk_grid_set_row_spacing(GTK_GRID(g_grid), 8);
    gtk_widget_set_halign(g_grid, GTK_ALIGN_START);
    gtk_widget_set_valign(g_grid, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(gridbox), g_grid, FALSE, FALSE, 0);
    /* empty result: "Search in packages" (hidden until refilter shows it) */
    if (g_pkg_info) {
        g_pkg_search = gtk_button_new();
        gtk_button_set_relief(GTK_BUTTON(g_pkg_search), GTK_RELIEF_NONE);
        GtkWidget *pb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GIcon *gi = g_app_info_get_icon(g_pkg_info);
        if (gi)
            gtk_box_pack_start(GTK_BOX(pb),
                gtk_image_new_from_gicon(gi, GTK_ICON_SIZE_DND), FALSE, FALSE, 0);
        /* ellipsized: a long query must not widen the grid (no h-scroll) */
        g_pkg_label = gtk_label_new(NULL);
        gtk_label_set_ellipsize(GTK_LABEL(g_pkg_label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(g_pkg_label), 50);
        gtk_box_pack_start(GTK_BOX(pb), g_pkg_label, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(g_pkg_search), pb);
        gtk_widget_show_all(pb);
        gtk_widget_set_focus_on_click(g_pkg_search, FALSE);
        gtk_widget_set_halign(g_pkg_search, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_top(g_pkg_search, 48);
        gtk_style_context_add_class(
            gtk_widget_get_style_context(g_pkg_search), "pkg-search");
        gtk_widget_set_no_show_all(g_pkg_search, TRUE);
        g_signal_connect(g_pkg_search, "clicked",
            G_CALLBACK(on_pkg_search_clicked), NULL);
        gtk_box_pack_start(GTK_BOX(gridbox), g_pkg_search, FALSE, FALSE, 0);
    }

    make_tiles();

    /* bottom bar: counter + help */
    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_pack_start(GTK_BOX(vbox), bottom, FALSE, FALSE, 0);
    g_count = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_count), "count");
    gtk_box_pack_start(GTK_BOX(bottom), g_count, FALSE, FALSE, 0);
    GtkWidget *hint = gtk_label_new(
        _("Super: open/close   •   Esc: close   •   Arrows: select   •   Enter: open"));
    gtk_style_context_add_class(gtk_widget_get_style_context(hint), "hint");
    gtk_box_pack_end(GTK_BOX(bottom), hint, FALSE, FALSE, 0);

    /* Esc/Super close; no hide-on-focus-out (deliberate: with the
     * Super hotkey + fullscreen it would flicker). */
    g_signal_connect(g_win, "key-press-event", G_CALLBACK(on_win_key), NULL);
    /* click on background (not on a tile): close */
    gtk_widget_add_events(g_win, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
    g_signal_connect(g_win, "button-press-event", G_CALLBACK(on_win_press), NULL);
    g_signal_connect(g_win, "button-release-event", G_CALLBACK(on_win_release), NULL);
}

/* ---------- Super key observer (XRecord observer thread, no grab) ----------
 * XRecord only *watches* the key stream: nothing is grabbed, so Openbox
 * keeps every Super+key binding. A lone press/release of Super toggles. */

typedef struct {
    int kc_l, kc_r;
} HkKeys;

static void hk_record_cb(XPointer priv, XRecordInterceptData *d) {
    HkKeys *k = (HkKeys *)priv;
    if (d->category == XRecordFromServer && d->data) {
        const xEvent *ev = (const xEvent *)d->data;
        int type = ev->u.u.type & 0x7f;
        int kc = ev->u.u.detail;
        unsigned state = ev->u.keyButtonPointer.state;
        gboolean is_super = (kc == k->kc_l || kc == k->kc_r);
        /* Super pressed while Ctrl/Alt/Shift are held belongs to someone
         * else (cocon-ctrl's Ctrl+Super, WM chords): never a toggle. */
        gboolean plain = !(state & (ControlMask | ShiftMask | Mod1Mask));
        if (type == KeyPress) {
            if (is_super && plain) {
                g_super_armed = TRUE;
                g_other_key = FALSE;
            } else if (g_super_armed) {
                g_other_key = TRUE; /* Super + another key: not a toggle */
            }
        } else if (type == KeyRelease) {
            if (is_super && g_super_armed) {
                g_super_armed = FALSE;
                if (!g_other_key)
                    g_main_context_invoke(NULL, toggle_in_main, NULL);
                g_other_key = FALSE;
            }
        }
    }
    XRecordFreeData(d);
}

static void *super_thread(void *unused) {
    (void)unused;
    static HkKeys keys;
    Display *ctl = XOpenDisplay(NULL);
    Display *data = XOpenDisplay(NULL);
    int major, minor;
    if (!ctl || !data || !XRecordQueryVersion(ctl, &major, &minor)) {
        g_warning("cocon-dash: XRecord extension unavailable, no Super hotkey");
        return NULL;
    }
    XSynchronize(ctl, True);
    keys.kc_l = XKeysymToKeycode(ctl, XK_Super_L);
    keys.kc_r = XKeysymToKeycode(ctl, XK_Super_R);
    XRecordRange *range = XRecordAllocRange();
    range->device_events.first = KeyPress;
    range->device_events.last = KeyRelease;
    XRecordClientSpec spec = XRecordAllClients;
    XRecordContext rc = XRecordCreateContext(ctl, 0, &spec, 1, &range, 1);
    XFree(range);
    if (!rc || !XRecordEnableContext(data, rc, hk_record_cb, (XPointer)&keys))
        g_warning("cocon-dash: XRecord context failed, no Super hotkey");
    /* only reached on failure: EnableContext blocks while recording */
    XCloseDisplay(data);
    XCloseDisplay(ctl);
    return NULL;
}

/* Test probe: COCON_DASH_DEBUG=1 prints per-category counts and a few
 * queries, without opening the window. Verifies end-to-end matching
 * (.desktop loading + filters) with no GUI driver. */
static void debug_dump_counts(void) {
    if (!getenv("COCON_DASH_DEBUG")) return;
    char *save_cat = g_cat;
    char **save_words = g_words;
    g_printerr("cocon-dash-debug: %u apps loaded\n", g_apps->len);
    for (int i = 0; CATS[i][1]; i++) {
        g_free(g_cat);
        g_cat = g_strdup(CATS[i][0]);
        g_words = NULL;
        int n = 0;
        for (guint j = 0; j < g_apps->len; j++)
            if (app_matches(g_apps->pdata[j])) n++;
        g_printerr("cocon-dash-debug: cat %-12s -> %d\n", CATS[i][1], n);
    }
    const char *probes[] = { "video", "video player", "fire", "calc", "zzz_no_match_zzz", NULL };
    g_free(g_cat);
    g_cat = NULL;
    for (int p = 0; probes[p]; p++) {
        char *fq = fold_str(probes[p]);
        char **w = g_strsplit_set(fq, " \t", -1);
        g_free(fq);
        g_words = w;
        int n = 0;
        const char *first = NULL;
        for (guint j = 0; j < g_apps->len; j++)
            if (app_matches(g_apps->pdata[j])) { n++; if (!first) first = ((CoconApp *)g_apps->pdata[j])->name; }
        g_printerr("cocon-dash-debug: q \"%s\" -> %d (1st: %s)\n",
            probes[p], n, first ? first : "-");
        g_strfreev(w);
    }
    g_cat = save_cat;
    g_words = save_words;
}

/* ---------- package upgrade ---------- */

/* An upgrade replaces the binary under the running daemon, which would
 * keep the old code until logout. Watch our own file: once it is a new
 * one and the dash is hidden, exec it. Same pid, so cocon-session still
 * knows its child, and it works in any session. */
static GFileMonitor *g_exe_mon = NULL;
static char *g_exe = NULL;
static guint g_exe_timer = 0;

static gboolean exe_restart(gpointer u) {
    (void)u;
    GStatBuf cur, now;
    if (g_win && gtk_widget_is_visible(g_win))
        return G_SOURCE_CONTINUE; /* in use: try again later */
    g_exe_timer = 0;
    /* same file, or package removed: nothing to run */
    if (g_stat("/proc/self/exe", &cur) || g_stat(g_exe, &now)
        || (cur.st_ino == now.st_ino && cur.st_dev == now.st_dev))
        return G_SOURCE_REMOVE;
    char *argv[] = { g_exe, "--daemon", NULL };
    execv(g_exe, argv);
    g_warning("cocon-dash: cannot restart %s: %s", g_exe, g_strerror(errno));
    return G_SOURCE_REMOVE;
}

static void on_exe_changed(GFileMonitor *m, GFile *f, GFile *o,
                           GFileMonitorEvent e, gpointer u) {
    (void)m; (void)f; (void)o; (void)e; (void)u;
    if (g_exe_timer) g_source_remove(g_exe_timer);
    g_exe_timer = g_timeout_add_seconds(3, exe_restart, NULL); /* copy done */
}

static void exe_watch(void) {
    g_exe = g_file_read_link("/proc/self/exe", NULL);
    if (!g_exe) return;
    GFile *f = g_file_new_for_path(g_exe);
    g_exe_mon = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
    g_object_unref(f);
    if (g_exe_mon)
        g_signal_connect(g_exe_mon, "changed", G_CALLBACK(on_exe_changed), NULL);
}

/* ---------- application ---------- */

static void on_activate(GApplication *app, gpointer u) {
    (void)app; (void)u;
    if (g_daemon && g_win && !gtk_widget_is_visible(g_win))
        return; /* daemon: stay hidden until Super */
    dash_toggle();
}

static void on_startup(GApplication *app, gpointer u) {
    (void)app; (void)u;
    g_unsetenv("GDK_GL");   /* read by gtk_init, not for launched apps */
    load_apps();
    g_ptr_array_sort(g_apps, app_cmp); /* case-insensitive alphabetical sort */
    g_signal_connect(g_app_info_monitor_get(), "changed",
        G_CALLBACK(on_apps_changed), NULL);
    fav_reload();
    fav_watch();
    build_ui();
    refilter();
    debug_dump_counts();
    if (g_daemon) {
        pthread_t th;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_create(&th, &at, super_thread, NULL);
        pthread_attr_destroy(&at);
        exe_watch();
        g_application_hold(G_APPLICATION(g_app)); /* stay alive while hidden */
    }
}

static gint on_cmdline(GApplication *app, GApplicationCommandLine *cl, gpointer u) {
    (void)u;
    int argc; char **argv = g_application_command_line_get_arguments(cl, &argc);
    gboolean do_toggle = FALSE, do_show = FALSE, do_hide = FALSE, do_quit = FALSE;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--toggle")) do_toggle = TRUE;
        else if (!strcmp(argv[i], "--show")) do_show = TRUE;
        else if (!strcmp(argv[i], "--hide")) do_hide = TRUE;
        else if (!strcmp(argv[i], "--quit") || !strcmp(argv[i], "-q")) do_quit = TRUE;
        else if (!strcmp(argv[i], "--daemon")) g_daemon = TRUE;
    }
    g_strfreev(argv);
    if (do_quit) { g_application_quit(app); return 0; }
    if (do_hide) dash_hide();
    else if (do_show) dash_show();
    else if (do_toggle) dash_toggle();
    else g_application_activate(app);
    return 0;
}

int main(int argc, char **argv) {
    /* No accessibility bus on SliTaz (neither at-spi-bus-launcher nor
     * gsettings schemas): cut the atk bridge before GTK init, otherwise every
     * launch logs "Couldn't connect to accessibility bus". No screen
     * reader involved here (LXDE kiosk). */
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    /* GTK 3 loads libGL and the Mesa driver when it opens the display,
     * only to pick visuals: about 2.5 MiB per process, and we never draw
     * with GL. Dropped again at startup, so launched apps keep GL. */
    g_setenv("GDK_GL", "disable", TRUE);
    /* i18n: source strings are English, translations ship as .mo (see po/). */
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--daemon")) g_daemon = TRUE;

    g_app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g_app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(g_app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(g_app, "command-line", G_CALLBACK(on_cmdline), NULL);
    int st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    return st;
}
