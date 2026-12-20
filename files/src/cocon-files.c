/* cocon-files — simple, fast and modern file manager for SliTaz LXDE (GTK3).
 *
 * One window = one folder. Header bar with back/forward, a breadcrumb
 * path bar (Ctrl+L or typing "/" or "~" turns it into a location entry),
 * search, grid/list toggle and a small menu. Places sidebar
 * (GtkPlacesSidebar: bookmarks, drives, trash, connected servers; no
 * network browsing, servers by address: sftp://, ftp://).
 * Grid or list view sharing one model, live folder monitor, image
 * thumbnails from/to the freedesktop cache (~/.cache/thumbnails/normal).
 *
 * File operations (copy, move, link, trash, delete) run in a worker
 * thread with a progress row and a conflict dialog (skip, keep both,
 * replace/merge). Drag and drop is done by hand so that dragging a
 * multi-selection always works: same filesystem = move, other
 * filesystem = copy, Ctrl = copy, Shift = move, Ctrl+Shift = link,
 * dropping a selection on its own folder is a no-op.
 *
 * Desktop (--desktop): one window per monitor draws the wallpaper (also
 * set as the root pixmap for pseudo-transparent panels); the primary one
 * shows ~/Desktop as an automatic column grid, same model and actions as
 * a folder window. Right click gives our menu, never the WM one.
 *
 * Usage: cocon-files [FOLDER|FILE...]
 *        cocon-files --desktop
 * Debug: COCON_FILES_DEBUG=1
 * Config: ~/.config/cocon/files.conf ([files] written on window close and
 * reloaded when edited by hand,
 * [desktop] by the background dialog; first run reads pcmanfm's)
 *
 * Build: see src/Makefile. Runtime deps: gtk+3. USB drives mount through
 * cocon-ctrl-helper (cocon-ctrl); gvfs-udisks2 takes over when installed.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#define _GNU_SOURCE     /* nftw */
#include <ftw.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <cairo-xlib.h>
#include <X11/Xatom.h>
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <gio/gunixmounts.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <malloc.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-files"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif
#ifndef VERSION
#define VERSION "dev"
#endif

#define APP_ID      "org.slitaz.cocon.files"
#define LIST_ICON   24
#define THUMB_SIZE  128
#define THUMB_MAX   (64 * 1024 * 1024)

#define LOAD_ATTRS \
    "standard::type,standard::name,standard::display-name,standard::size," \
    "standard::icon,standard::fast-content-type,standard::is-hidden," \
    "standard::is-backup,standard::is-symlink,standard::symlink-target," \
    "time::modified,unix::mode,trash::orig-path,trash::deletion-date"

static const int zoom_levels[] = { 32, 48, 64, 96, 128 };
#define N_ZOOM ((int)G_N_ELEMENTS(zoom_levels))

enum {
    COL_FILE, COL_INFO, COL_NAME, COL_FOLD, COL_KEY, COL_IS_DIR, COL_HIDDEN,
    COL_SIZE, COL_MTIME, COL_SIZE_STR, COL_DATE_STR, COL_TYPE_STR,
    COL_ICON, COL_SMALL, COL_THUMB, N_COLS
};

enum { SORT_NAME, SORT_SIZE, SORT_MTIME, SORT_TYPE, N_SORT };
static const char *sort_names[] = { "name", "size", "mtime", "type" };

typedef enum { OP_COPY, OP_MOVE, OP_LINK, OP_TRASH, OP_DELETE, OP_EXTRACT,
               OP_COMPRESS } OpKind;
static const char *op_verbs[] = {
    N_("Copying"), N_("Moving"), N_("Linking"), N_("Moving to trash"),
    N_("Deleting"), N_("Extracting"), N_("Compressing")
};

enum { ANS_NONE, ANS_SKIP, ANS_RENAME, ANS_REPLACE, ANS_CANCEL };

/* ---------- state ---------- */

static struct {
    gboolean list_view, show_hidden, sort_desc, show_menubar;
    int icon_size, sort, width, height, sidebar;
    char *archive;      /* last format of a new archive, ".tar.gz" */
    char *terminal;
} cfg = { FALSE, FALSE, FALSE, TRUE, 64, SORT_NAME, 960, 620, 190, NULL, NULL };

typedef struct Win Win;
struct Win {
    guint id;
    GtkWidget *window, *menubar, *back_btn, *fwd_btn, *path_stack, *pathbar, *location;
    GtkWidget *search_btn, *search_bar, *search_entry, *view_img;
    GtkWidget *paned, *sidebar, *stack, *icon_sw, *list_sw;
    GtkWidget *icon_view, *tree_view, *status, *empty, *ops_box;
    GtkWidget *trash_bar, *trash_btn, *usb_list, *sidebar_bm, *bm_sep;
    GtkCellRenderer *icon_pix, *icon_text;
    GtkTreeViewColumn *cols[N_SORT];
    GtkListStore *store;
    GtkTreeModel *filter;
    GHashTable *rows;           /* name -> GtkTreeIter* (ListStore iters persist) */
    GFile *dir, *trail;
    GFileMonitor *monitor;
    GCancellable *load_cancel;
    GList *back, *fwd;
    char *search, *select_after, *error;
    gboolean list, loading;
    gboolean mounted;           /* remote folder just mounted: no retry */
    guint load_timer, status_idle;
    /* drag source / click handling */
    gboolean drag_armed, pending_ctrl;
    double drag_x, drag_y;
    GtkTreePath *pending;
    int anchor;
    /* drop */
    GdkDragContext *dnd_ctx;
    GList *dnd_files;
    char *dnd_src_fs;
    gboolean dnd_waiting, dnd_dropped;
    GtkWidget *dnd_widget;
    int dnd_x, dnd_y;
    guint dnd_time, scroll_timer;
    int scroll_dir;
    GFile *fs_file;
    char *fs_id;
    /* desktop: own drawing area instead of the icon/list views */
    gboolean desktop, dk_rubber;
    GtkWidget *desk;
    GHashTable *dk_sel;         /* selected names */
    int dk_ox, dk_oy, dk_rows, dk_ch, dk_drop, dk_hover, dk_cursor;
    double rx0, ry0, rx1, ry1;
};

static GtkApplication *app;
static GList *wins;
static guint win_seq;
static GHashTable *icon_cache, *desc_cache, *thumb_types;
static GThreadPool *thumb_pool;
static GtkTargetList *drag_targets;
static GdkAtom atom_gnome;
static GList *clip_files;
static gboolean clip_cut;
static Win *desk;               /* the desktop (primary monitor), NULL when off */
static gboolean as_root;        /* own instance, red banner, no Open as Root */

static const GtkTargetEntry drop_targets[] = { { "text/uri-list", 0, 0 } };

static Win *win_new(GFile *loc);
static int desk_index_at(Win *w, double x, double y);
static void desk_cell_rect(Win *w, int i, GdkRectangle *r);
static void desk_sel_changed(Win *w);
static void act_background(Win *w);
static void win_open(Win *w, GFile *dir, gboolean history);
static void load_dir(Win *w);
static void usb_select(Win *w);
static void remote_mount(Win *w);
static void status_later(Win *w);
static void dbg_layout(Win *w);
static void op_start(Win *w, OpKind kind, GList *files, GFile *dest);

static gboolean dbg(void) {
    return g_getenv("COCON_FILES_DEBUG") != NULL;
}

/* ---------- config ---------- */

static char *cfg_path(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "files.conf", NULL);
}

static int kf_int(GKeyFile *kf, const char *key, int def) {
    GError *e = NULL;
    int v = g_key_file_get_integer(kf, "files", key, &e);
    if (e) {
        g_error_free(e);
        return def;
    }
    return v;
}

/* [files] as last read or written by us: a change of files.conf that
 * leaves it alone (cocon-ctrl writing [desktop]) keeps the settings
 * changed in the open windows and not saved yet. */
static char *files_seen;

static char *files_dump(GKeyFile *kf) {
    GString *s = g_string_new(NULL);
    char **keys = g_key_file_get_keys(kf, "files", NULL, NULL);
    for (int i = 0; keys && keys[i]; i++) {
        char *v = g_key_file_get_value(kf, "files", keys[i], NULL);
        g_string_append_printf(s, "%s=%s\n", keys[i], v ? v : "");
        g_free(v);
    }
    g_strfreev(keys);
    return g_string_free(s, FALSE);
}

static void cfg_load(void) {
    GKeyFile *kf = g_key_file_new();
    char *p = cfg_path(), *s;
    gboolean ok = g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL);
    g_free(files_seen);
    files_seen = files_dump(kf);
    if (ok) {
        if ((s = g_key_file_get_string(kf, "files", "view", NULL))) {
            cfg.list_view = strcmp(s, "list") == 0;
            g_free(s);
        }
        if ((s = g_key_file_get_string(kf, "files", "sort", NULL))) {
            for (int i = 0; i < N_SORT; i++)
                if (strcmp(s, sort_names[i]) == 0)
                    cfg.sort = i;
            g_free(s);
        }
        cfg.show_hidden = g_key_file_get_boolean(kf, "files", "show-hidden", NULL);
        cfg.sort_desc = g_key_file_get_boolean(kf, "files", "sort-reversed", NULL);
        cfg.show_menubar = !g_key_file_has_key(kf, "files", "show-menubar", NULL)
                         || g_key_file_get_boolean(kf, "files", "show-menubar", NULL);
        cfg.icon_size = kf_int(kf, "icon-size", cfg.icon_size);
        cfg.width = kf_int(kf, "width", cfg.width);
        cfg.height = kf_int(kf, "height", cfg.height);
        cfg.sidebar = kf_int(kf, "sidebar", cfg.sidebar);
        g_free(cfg.terminal);
        cfg.terminal = g_key_file_get_string(kf, "files", "terminal", NULL);
        g_free(cfg.archive);
        cfg.archive = g_key_file_get_string(kf, "files", "archive", NULL);
    }
    int best = zoom_levels[0];
    for (int i = 0; i < N_ZOOM; i++)
        if (zoom_levels[i] <= cfg.icon_size)
            best = zoom_levels[i];
    cfg.icon_size = best;
    cfg.width = MAX(cfg.width, 480);
    cfg.height = MAX(cfg.height, 320);
    cfg.sidebar = CLAMP(cfg.sidebar, 120, 400);
    if (!cfg.terminal || !*cfg.terminal) {
        g_free(cfg.terminal);
        cfg.terminal = g_strdup("terminal");
    }
    g_key_file_free(kf);
    g_free(p);
}

static void cfg_save(void) {
    GKeyFile *kf = g_key_file_new();
    char *p = cfg_path(), *d = g_path_get_dirname(p);
    g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_string(kf, "files", "view", cfg.list_view ? "list" : "grid");
    g_key_file_set_string(kf, "files", "sort", sort_names[cfg.sort]);
    g_key_file_set_boolean(kf, "files", "sort-reversed", cfg.sort_desc);
    g_key_file_set_boolean(kf, "files", "show-hidden", cfg.show_hidden);
    g_key_file_set_boolean(kf, "files", "show-menubar", cfg.show_menubar);
    g_key_file_set_integer(kf, "files", "icon-size", cfg.icon_size);
    g_key_file_set_integer(kf, "files", "width", cfg.width);
    g_key_file_set_integer(kf, "files", "height", cfg.height);
    g_key_file_set_integer(kf, "files", "sidebar", cfg.sidebar);
    if (cfg.archive)
        g_key_file_set_string(kf, "files", "archive", cfg.archive);
    /* terminal is never written: a hand-set value is kept by the load
     * above, the built-in default stays free to change */
    g_mkdir_with_parents(d, 0755);
    g_key_file_save_to_file(kf, p, NULL);
    g_free(files_seen);
    files_seen = files_dump(kf);
    g_key_file_free(kf);
    g_free(p);
    g_free(d);
}

/* ---------- small helpers ---------- */

static Win *win_by_id(guint id) {
    for (GList *l = wins; l; l = l->next)
        if (((Win *)l->data)->id == id)
            return l->data;
    return NULL;
}

static GtkWindow *parent_for(guint id) {
    Win *w = win_by_id(id);
    if (!w && wins)
        w = wins->data;
    return w ? GTK_WINDOW(w->window) : NULL;
}

static void error_dialog(GtkWindow *parent, const char *msg, const char *detail) {
    GtkWidget *d = gtk_message_dialog_new(parent,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", msg);
    gtk_window_set_title(GTK_WINDOW(d), g_get_application_name());
    if (detail)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static gboolean confirm(GtkWindow *parent, const char *msg, const char *detail,
                        const char *ok) {
    GtkWidget *d = gtk_message_dialog_new(parent,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", msg);
    if (detail)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail);
    gtk_dialog_add_button(GTK_DIALOG(d), _("_Cancel"), GTK_RESPONSE_CANCEL);
    GtkWidget *b = gtk_dialog_add_button(GTK_DIALOG(d), ok, GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "destructive-action");
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    gboolean r = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
    gtk_widget_destroy(d);
    return r;
}

static gboolean in_trash(GFile *f) {
    return f && g_file_has_uri_scheme(f, "trash");
}

static gboolean is_home(GFile *f) {
    GFile *h = g_file_new_for_path(g_get_home_dir());
    gboolean r = g_file_equal(f, h);
    g_object_unref(h);
    return r;
}

static char *display_name(GFile *f) {
    if (is_home(f))
        return g_strdup(_("Home"));
    GFileInfo *i = g_file_query_info(f, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME,
                                     G_FILE_QUERY_INFO_NONE, NULL, NULL);
    char *s = NULL;
    if (i && g_file_info_get_display_name(i))
        s = g_strdup(g_file_info_get_display_name(i));
    if (i)
        g_object_unref(i);
    if (!s && in_trash(f))
        s = g_strdup(_("Trash"));
    if (!s && !g_file_is_native(f)) {     /* server not mounted (yet) */
        GFile *p = g_file_get_parent(f);
        if (p) {
            s = g_file_get_basename(f);
            g_object_unref(p);
        } else {
            char *uri = g_file_get_uri(f), *h = strstr(uri, "://");
            if (h) {
                h += 3;
                h[strcspn(h, "/")] = 0;
                s = g_uri_unescape_string(h, NULL);
            }
            g_free(uri);
        }
    }
    return s ? s : g_file_get_parse_name(f);
}

static char *fs_id(GFile *f) {
    GFileInfo *i = g_file_query_info(f, G_FILE_ATTRIBUTE_ID_FILESYSTEM,
                                     G_FILE_QUERY_INFO_NONE, NULL, NULL);
    char *s = NULL;
    if (i) {
        s = g_strdup(g_file_info_get_attribute_string(i, G_FILE_ATTRIBUTE_ID_FILESYSTEM));
        g_object_unref(i);
    }
    return s;
}

static void files_free(GList *l) {
    g_list_free_full(l, g_object_unref);
}

static char *fmt_date(gint64 t) {
    if (t <= 0)
        return g_strdup("");
    GDateTime *d = g_date_time_new_from_unix_local(t);
    GDateTime *now = g_date_time_new_now_local();
    const char *f = "%e %b %Y";
    if (g_date_time_get_year(d) == g_date_time_get_year(now))
        f = g_date_time_get_day_of_year(d) == g_date_time_get_day_of_year(now)
            ? "%H:%M" : "%e %b, %H:%M";
    char *s = g_date_time_format(d, f);
    g_date_time_unref(d);
    g_date_time_unref(now);
    return g_strstrip(s);
}

static const char *type_desc(const char *ct) {
    if (!ct)
        return "";
    char *d = g_hash_table_lookup(desc_cache, ct);
    if (!d) {
        d = g_content_type_get_description(ct);
        g_hash_table_insert(desc_cache, g_strdup(ct), d);
    }
    return d;
}

/* "name (copy).ext", "name (copy 2).ext", ... (.tar.* kept whole) */
static GFile *unique_child(GFile *dir, const char *name) {
    const char *dot = strrchr(name, '.'), *tar = g_strrstr(name, ".tar.");
    if (tar && tar > name && !strchr(tar + 5, '.'))
        dot = tar;
    if (!dot || dot == name)
        dot = name + strlen(name);
    char *stem = g_strndup(name, dot - name);
    for (int i = 1; ; i++) {
        char *n = i == 1
            ? g_strdup_printf("%s (%s)%s", stem, _("copy"), dot)
            : g_strdup_printf("%s (%s %d)%s", stem, _("copy"), i, dot);
        GFile *f = g_file_get_child(dir, n);
        g_free(n);
        if (!g_file_query_exists(f, NULL)) {
            g_free(stem);
            return f;
        }
        g_object_unref(f);
    }
}

/* ---------- icons and thumbnails ---------- */

static GdkPixbuf *load_icon(GIcon *gicon, int size, gboolean link) {
    char *s = gicon ? g_icon_to_string(gicon) : NULL;
    char *key = g_strdup_printf("%d%s:%s", size, link ? "L" : "", s ? s : "");
    g_free(s);
    GdkPixbuf *pix = g_hash_table_lookup(icon_cache, key);
    if (pix) {
        g_free(key);
        return g_object_ref(pix);
    }
    GtkIconTheme *th = gtk_icon_theme_get_default();
    GtkIconInfo *ii = NULL;
    if (gicon)
        ii = gtk_icon_theme_lookup_by_gicon(th, gicon, size, GTK_ICON_LOOKUP_FORCE_SIZE);
    if (!ii)
        ii = gtk_icon_theme_lookup_icon(th, "text-x-generic", size, GTK_ICON_LOOKUP_FORCE_SIZE);
    if (ii) {
        pix = gtk_icon_info_load_icon(ii, NULL);
        g_object_unref(ii);
    }
    if (!pix) {
        pix = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, size, size);
        gdk_pixbuf_fill(pix, 0);
    }
    if (link) {
        GdkPixbuf *e = gtk_icon_theme_load_icon(th, "emblem-symbolic-link",
                           MAX(10, size / 3), GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
        if (e) {
            GdkPixbuf *c = gdk_pixbuf_add_alpha(pix, FALSE, 0, 0, 0);
            int ew = MIN(gdk_pixbuf_get_width(e), gdk_pixbuf_get_width(c));
            int eh = MIN(gdk_pixbuf_get_height(e), gdk_pixbuf_get_height(c));
            int dx = gdk_pixbuf_get_width(c) - ew, dy = gdk_pixbuf_get_height(c) - eh;
            gdk_pixbuf_composite(e, c, dx, dy, ew, eh, dx, dy, 1, 1,
                                 GDK_INTERP_BILINEAR, 255);
            g_object_unref(e);
            g_object_unref(pix);
            pix = c;
        }
    }
    g_hash_table_insert(icon_cache, key, g_object_ref(pix));
    return pix;
}

static GdkPixbuf *fit(GdkPixbuf *src, int size) {
    int w = gdk_pixbuf_get_width(src), h = gdk_pixbuf_get_height(src);
    if (w <= size && h <= size)
        return g_object_ref(src);
    double s = MIN((double)size / w, (double)size / h);
    return gdk_pixbuf_scale_simple(src, MAX(1, (int)(w * s)), MAX(1, (int)(h * s)),
                                   GDK_INTERP_BILINEAR);
}

typedef struct {
    guint win;
    GCancellable *cancel;
    GFile *file;
    char *name;
    gint64 mtime;
    GdkPixbuf *pix;
} Thumb;

static void row_icons(Win *w, GtkTreeIter *it);

static gboolean thumb_done(gpointer data) {
    Thumb *t = data;
    Win *w = win_by_id(t->win);
    if (t->pix && w && !g_cancellable_is_cancelled(t->cancel)) {
        GtkTreeIter *it = g_hash_table_lookup(w->rows, t->name);
        gint64 mt = 0;
        if (it)
            gtk_tree_model_get(GTK_TREE_MODEL(w->store), it, COL_MTIME, &mt, -1);
        if (it && mt == t->mtime) {
            gtk_list_store_set(w->store, it, COL_THUMB, t->pix, -1);
            row_icons(w, it);
        }
    }
    if (t->pix)
        g_object_unref(t->pix);
    g_object_unref(t->cancel);
    g_object_unref(t->file);
    g_free(t->name);
    g_free(t);
    return G_SOURCE_REMOVE;
}

/* Worker thread: cached thumbnail when fresh, else load + save one. */
static void thumb_work(gpointer data, gpointer user) {
    Thumb *t = data;
    (void)user;
    char *path = g_file_get_path(t->file);
    if (path && !g_cancellable_is_cancelled(t->cancel)) {
        char *uri = g_file_get_uri(t->file);
        char *md5 = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
        char *base = g_strconcat(md5, ".png", NULL);
        char *tdir = g_build_filename(g_get_user_cache_dir(), "thumbnails", "normal", NULL);
        char *tp = g_build_filename(tdir, base, NULL);
        GdkPixbuf *pix = gdk_pixbuf_new_from_file(tp, NULL);
        if (pix) {
            const char *mt = gdk_pixbuf_get_option(pix, "tEXt::Thumb::MTime");
            if (!mt || g_ascii_strtoll(mt, NULL, 10) != t->mtime)
                g_clear_object(&pix);
        }
        int w = 0, h = 0;
        if (!pix && gdk_pixbuf_get_file_info(path, &w, &h)) {
            gboolean small = w <= THUMB_SIZE && h <= THUMB_SIZE;
            pix = small ? gdk_pixbuf_new_from_file(path, NULL)
                        : gdk_pixbuf_new_from_file_at_size(path, THUMB_SIZE, THUMB_SIZE, NULL);
            if (pix) {
                GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(pix);
                g_object_unref(pix);
                pix = o;
            }
            if (pix && !small && !g_str_has_prefix(path, tdir)) {
                char mt[32], *tmp = g_strconcat(tp, ".cocon-tmp", NULL);
                g_snprintf(mt, sizeof mt, "%" G_GINT64_FORMAT, t->mtime);
                g_mkdir_with_parents(tdir, 0700);
                if (gdk_pixbuf_save(pix, tmp, "png", NULL, "tEXt::Thumb::URI", uri,
                                    "tEXt::Thumb::MTime", mt, NULL)) {
                    g_chmod(tmp, 0600);
                    g_rename(tmp, tp);
                }
                g_free(tmp);
            }
        }
        t->pix = pix;
        g_free(uri);
        g_free(md5);
        g_free(base);
        g_free(tdir);
        g_free(tp);
    }
    g_free(path);
    g_idle_add(thumb_done, t);
}

static void thumb_queue(Win *w, GFile *f, const char *name, gint64 mtime) {
    if (!g_file_is_native(f))
        return;
    Thumb *t = g_new0(Thumb, 1);
    t->win = w->id;
    t->cancel = g_object_ref(w->load_cancel);
    t->file = g_object_ref(f);
    t->name = g_strdup(name);
    t->mtime = mtime;
    g_thread_pool_push(thumb_pool, t, NULL);
}

/* ---------- model ---------- */

static int sort_cmp(GtkTreeModel *m, GtkTreeIter *a, GtkTreeIter *b, gpointer data) {
    int col = GPOINTER_TO_INT(data);
    GtkSortType order;
    gboolean da, db;
    char *ka, *kb;
    gint64 na = 0, nb = 0;
    gtk_tree_sortable_get_sort_column_id(GTK_TREE_SORTABLE(m), NULL, &order);
    gtk_tree_model_get(m, a, COL_IS_DIR, &da, COL_KEY, &ka, -1);
    gtk_tree_model_get(m, b, COL_IS_DIR, &db, COL_KEY, &kb, -1);
    int r = 0;
    if (da != db) {
        /* folders first, whatever the order (the store negates for DESC) */
        r = da ? -1 : 1;
        if (order == GTK_SORT_DESCENDING)
            r = -r;
    } else if (col == SORT_SIZE || col == SORT_MTIME) {
        int c = col == SORT_SIZE ? COL_SIZE : COL_MTIME;
        gtk_tree_model_get(m, a, c, &na, -1);
        gtk_tree_model_get(m, b, c, &nb, -1);
        r = na < nb ? -1 : na > nb;
    } else if (col == SORT_TYPE) {
        char *ta, *tb;
        gtk_tree_model_get(m, a, COL_TYPE_STR, &ta, -1);
        gtk_tree_model_get(m, b, COL_TYPE_STR, &tb, -1);
        r = g_strcmp0(ta, tb);
        g_free(ta);
        g_free(tb);
    }
    if (r == 0)
        r = g_strcmp0(ka, kb);
    g_free(ka);
    g_free(kb);
    return r;
}

static gboolean visible_fn(GtkTreeModel *m, GtkTreeIter *it, gpointer data) {
    Win *w = data;
    gboolean hidden;
    char *fold;
    gtk_tree_model_get(m, it, COL_HIDDEN, &hidden, COL_FOLD, &fold, -1);
    gboolean vis = ((cfg.show_hidden && !w->desktop) || !hidden)
        && (!w->search || (fold && strstr(fold, w->search)));
    g_free(fold);
    return vis;
}

static GtkListStore *store_new(void) {
    GtkListStore *s = gtk_list_store_new(N_COLS, G_TYPE_FILE, G_TYPE_FILE_INFO,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN, G_TYPE_BOOLEAN,
        G_TYPE_INT64, G_TYPE_INT64, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        GDK_TYPE_PIXBUF, GDK_TYPE_PIXBUF, GDK_TYPE_PIXBUF);
    for (int i = 0; i < N_SORT; i++)
        gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(s), i, sort_cmp,
                                        GINT_TO_POINTER(i), NULL);
    return s;
}

#define DESK_ICON 48

static void row_icons(Win *w, GtkTreeIter *it) {
    GFileInfo *info;
    GdkPixbuf *thumb, *big, *small;
    int size = w->desktop ? DESK_ICON : cfg.icon_size;
    gtk_tree_model_get(GTK_TREE_MODEL(w->store), it, COL_INFO, &info, COL_THUMB, &thumb, -1);
    if (thumb) {
        big = fit(thumb, size);
        small = fit(thumb, LIST_ICON);
        g_object_unref(thumb);
    } else {
        GIcon *gi = g_file_info_get_icon(info);
        gboolean l = g_file_info_get_is_symlink(info);
        big = load_icon(gi, size, l);
        small = load_icon(gi, LIST_ICON, l);
    }
    gtk_list_store_set(w->store, it, COL_ICON, big, COL_SMALL, small, -1);
    g_object_unref(big);
    g_object_unref(small);
    g_object_unref(info);
}

static void row_set(Win *w, GtkTreeIter *it, GFile *file, GFileInfo *info) {
    const char *name = g_file_info_get_display_name(info);
    if (!name)
        name = g_file_info_get_name(info);
    gboolean dir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
    gboolean hidden = g_file_info_get_is_hidden(info) || g_file_info_get_is_backup(info);
    const char *ct = g_file_info_get_attribute_string(info,
                         G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE);
    gint64 size = dir ? 0 : g_file_info_get_size(info);
    gint64 mt = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
    char *fold = g_utf8_casefold(name, -1);
    char *key = g_utf8_collate_key_for_filename(name, -1);
    char *sz = dir ? g_strdup("") : g_format_size(size);
    char *date = fmt_date(mt);
    gtk_list_store_set(w->store, it, COL_FILE, file, COL_INFO, info, COL_NAME, name,
        COL_FOLD, fold, COL_KEY, key, COL_IS_DIR, dir, COL_HIDDEN, hidden,
        COL_SIZE, size, COL_MTIME, mt, COL_SIZE_STR, sz, COL_DATE_STR, date,
        COL_TYPE_STR, type_desc(ct), COL_THUMB, NULL, -1);
    g_free(fold);
    g_free(key);
    g_free(sz);
    g_free(date);
    row_icons(w, it);
    if (!dir && ct && size < THUMB_MAX && g_hash_table_contains(thumb_types, ct))
        thumb_queue(w, file, g_file_info_get_name(info), mt);
}

static void refresh_icons(Win *w) {
    GtkTreeIter it;
    GtkTreeModel *m = GTK_TREE_MODEL(w->store);
    if (!m || !gtk_tree_model_get_iter_first(m, &it))
        return;
    do
        row_icons(w, &it);
    while (gtk_tree_model_iter_next(m, &it));
}

/* ---------- selection ---------- */

static gint path_cmp(gconstpointer a, gconstpointer b) {
    return gtk_tree_path_compare(a, b);
}

static void paths_free(GList *l) {
    g_list_free_full(l, (GDestroyNotify)gtk_tree_path_free);
}

static GtkWidget *cur_view(Win *w) {
    return w->desktop ? w->desk : w->list ? w->tree_view : w->icon_view;
}

/* Desktop selection is a set of names: rows keep their name while
 * their index moves when files come and go. */
static char *row_name(GtkTreeModel *m, GtkTreeIter *it) {
    GFile *f;
    gtk_tree_model_get(m, it, COL_FILE, &f, -1);
    char *n = f ? g_file_get_basename(f) : NULL;
    if (f)
        g_object_unref(f);
    return n;
}

static gboolean desk_iter_selected(Win *w, GtkTreeIter *it) {
    char *n = row_name(w->filter, it);
    gboolean s = n && g_hash_table_contains(w->dk_sel, n);
    g_free(n);
    return s;
}

static void desk_sel_set(Win *w, GtkTreePath *p, gboolean on) {
    GtkTreeIter it;
    if (!w->filter || !gtk_tree_model_get_iter(w->filter, &it, p))
        return;
    char *n = row_name(w->filter, &it);
    if (n && on)
        g_hash_table_add(w->dk_sel, n);
    else if (n)
        g_hash_table_remove(w->dk_sel, n);
    if (!on)
        g_free(n);
}

static GList *sel_paths(Win *w) {
    if (w->desktop) {
        GList *l = NULL;
        GtkTreeIter it;
        int i = 0;
        gboolean ok = w->filter && gtk_tree_model_get_iter_first(w->filter, &it);
        for (; ok; ok = gtk_tree_model_iter_next(w->filter, &it), i++)
            if (desk_iter_selected(w, &it))
                l = g_list_prepend(l, gtk_tree_path_new_from_indices(i, -1));
        return g_list_reverse(l);
    }
    GList *l = w->list
        ? gtk_tree_selection_get_selected_rows(
              gtk_tree_view_get_selection(GTK_TREE_VIEW(w->tree_view)), NULL)
        : gtk_icon_view_get_selected_items(GTK_ICON_VIEW(w->icon_view));
    return g_list_sort(l, path_cmp);
}

static GList *sel_files(Win *w) {
    GList *paths = sel_paths(w), *files = NULL;
    for (GList *l = paths; l && w->filter; l = l->next) {
        GtkTreeIter it;
        GFile *f;
        if (gtk_tree_model_get_iter(w->filter, &it, l->data)) {
            gtk_tree_model_get(w->filter, &it, COL_FILE, &f, -1);
            files = g_list_prepend(files, f);
        }
    }
    paths_free(paths);
    return g_list_reverse(files);
}

static gboolean path_selected(Win *w, GtkTreePath *p) {
    GtkTreeIter it;
    if (w->desktop)
        return w->filter && gtk_tree_model_get_iter(w->filter, &it, p)
            && desk_iter_selected(w, &it);
    if (w->list)
        return gtk_tree_selection_path_is_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(w->tree_view)), p);
    return gtk_icon_view_path_is_selected(GTK_ICON_VIEW(w->icon_view), p);
}

static void sel_none(Win *w) {
    if (w->desktop) {
        g_hash_table_remove_all(w->dk_sel);
        desk_sel_changed(w);
    } else if (w->list)
        gtk_tree_selection_unselect_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(w->tree_view)));
    else
        gtk_icon_view_unselect_all(GTK_ICON_VIEW(w->icon_view));
}

static void sel_all(Win *w) {
    GtkTreeIter it;
    if (w->desktop) {
        gboolean ok = w->filter && gtk_tree_model_get_iter_first(w->filter, &it);
        for (; ok; ok = gtk_tree_model_iter_next(w->filter, &it))
            g_hash_table_add(w->dk_sel, row_name(w->filter, &it));
        desk_sel_changed(w);
    } else if (w->list)
        gtk_tree_selection_select_all(gtk_tree_view_get_selection(GTK_TREE_VIEW(w->tree_view)));
    else
        gtk_icon_view_select_all(GTK_ICON_VIEW(w->icon_view));
}

static void sel_path(Win *w, GtkTreePath *p, gboolean on) {
    if (w->desktop) {
        desk_sel_set(w, p, on);
        desk_sel_changed(w);
    } else if (w->list) {
        GtkTreeSelection *s = gtk_tree_view_get_selection(GTK_TREE_VIEW(w->tree_view));
        on ? gtk_tree_selection_select_path(s, p) : gtk_tree_selection_unselect_path(s, p);
    } else {
        on ? gtk_icon_view_select_path(GTK_ICON_VIEW(w->icon_view), p)
           : gtk_icon_view_unselect_path(GTK_ICON_VIEW(w->icon_view), p);
    }
}

static void select_only(Win *w, GtkTreePath *p) {
    if (w->desktop) {
        g_hash_table_remove_all(w->dk_sel);
        desk_sel_set(w, p, TRUE);
        w->dk_cursor = gtk_tree_path_get_indices(p)[0];
        desk_sel_changed(w);
    } else if (w->list) {
        gtk_tree_view_set_cursor(GTK_TREE_VIEW(w->tree_view), p, NULL, FALSE);
    } else {
        gtk_icon_view_unselect_all(GTK_ICON_VIEW(w->icon_view));
        gtk_icon_view_select_path(GTK_ICON_VIEW(w->icon_view), p);
        gtk_icon_view_set_cursor(GTK_ICON_VIEW(w->icon_view), p, NULL, FALSE);
    }
    w->anchor = gtk_tree_path_get_indices(p)[0];
}

static void select_range(Win *w, int a, int b) {
    if (a < 0)
        a = b;
    if (a > b) {
        int t = a;
        a = b;
        b = t;
    }
    sel_none(w);
    for (int i = a; i <= b; i++) {
        GtkTreePath *p = gtk_tree_path_new_from_indices(i, -1);
        sel_path(w, p, TRUE);
        gtk_tree_path_free(p);
    }
}

static void scroll_to(Win *w, GtkTreePath *p) {
    if (w->desktop)
        return;
    if (w->list)
        gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(w->tree_view), p, NULL, FALSE, 0, 0);
    else
        gtk_icon_view_scroll_to_path(GTK_ICON_VIEW(w->icon_view), p, FALSE, 0, 0);
}

static gboolean select_name(Win *w, const char *name) {
    GtkTreeIter *it = g_hash_table_lookup(w->rows, name), fit;
    if (!it || !w->filter || !gtk_tree_model_filter_convert_child_iter_to_iter(
            GTK_TREE_MODEL_FILTER(w->filter), &fit, it))
        return FALSE;
    GtkTreePath *p = gtk_tree_model_get_path(w->filter, &fit);
    select_only(w, p);
    scroll_to(w, p);
    gtk_tree_path_free(p);
    return TRUE;
}

/* ---------- status / empty state ---------- */

static gboolean status_update(gpointer data) {
    Win *w = data;
    w->status_idle = 0;
    if (w->desktop) {
        if (dbg() && !w->loading && !g_hash_table_size(w->dk_sel))
            dbg_layout(w);
        return G_SOURCE_REMOVE;
    }
    int total = w->filter ? gtk_tree_model_iter_n_children(w->filter, NULL) : 0;
    GList *paths = sel_paths(w);
    int n = g_list_length(paths);
    char *txt;
    if (w->loading) {
        txt = g_strdup(_("Loading…"));
    } else if (n == 0) {
        txt = g_strdup_printf(ngettext("%d item", "%d items", total), total);
    } else {
        gint64 size = 0;
        gboolean dirs = FALSE;
        char *name = NULL;
        for (GList *l = paths; l; l = l->next) {
            GtkTreeIter it;
            gboolean d;
            gint64 s;
            gtk_tree_model_get_iter(w->filter, &it, l->data);
            gtk_tree_model_get(w->filter, &it, COL_IS_DIR, &d, COL_SIZE, &s, -1);
            if (!name)
                gtk_tree_model_get(w->filter, &it, COL_NAME, &name, -1);
            dirs |= d;
            size += s;
        }
        char *sz = g_format_size(size);
        if (n == 1)
            txt = dirs ? g_strdup_printf(_("“%s” selected"), name)
                       : g_strdup_printf("“%s” (%s)", name, sz);
        else if (dirs)
            txt = g_strdup_printf(ngettext("%d item selected", "%d items selected", n), n);
        else
            txt = g_strdup_printf(ngettext("%d item selected (%s)",
                                           "%d items selected (%s)", n), n, sz);
        g_free(sz);
        g_free(name);
    }
    gtk_label_set_text(GTK_LABEL(w->status), txt);
    g_free(txt);
    paths_free(paths);

    const char *empty = NULL;
    if (w->error)
        empty = w->error;
    else if (w->loading && !w->filter)
        empty = _("Loading…");
    else if (!w->loading && total == 0)
        empty = w->search ? _("No results") : _("Folder is empty");
    gtk_label_set_text(GTK_LABEL(w->empty), empty ? empty : "");
    gtk_widget_set_visible(w->empty, empty != NULL);
    if (w->trash_bar) {
        gtk_widget_set_visible(w->trash_bar, in_trash(w->dir));
        gtk_widget_set_sensitive(w->trash_btn, w->loading || w->search || total > 0);
    }
    if (dbg()) {
        g_printerr("cocon-files: %" G_GINT64_FORMAT " ms status \"%s\" empty \"%s\"\n",
                   g_get_monotonic_time() / 1000,
                   gtk_label_get_text(GTK_LABEL(w->status)), empty ? empty : "");
        if (!w->loading && !n)
            dbg_layout(w);
    }
    return G_SOURCE_REMOVE;
}

/* COCON_FILES_DEBUG: dump visible item boxes in root coords (headless tests) */
static void dbg_layout(Win *w) {
    GtkWidget *v = cur_view(w);
    int ox, oy, n = w->filter ? gtk_tree_model_iter_n_children(w->filter, NULL) : 0;
    gdk_window_get_origin(gtk_widget_get_window(w->window), &ox, &oy);
    for (int i = 0; i < n && i < 40; i++) {
        GtkTreePath *p = gtk_tree_path_new_from_indices(i, -1);
        GtkTreeIter it;
        GdkRectangle r;
        char *name;
        int x, y;
        gtk_tree_model_get_iter(w->filter, &it, p);
        gtk_tree_model_get(w->filter, &it, COL_NAME, &name, -1);
        if (w->list) {
            gtk_tree_view_get_cell_area(GTK_TREE_VIEW(v), p, w->cols[SORT_NAME], &r);
            gtk_tree_view_convert_bin_window_to_widget_coords(GTK_TREE_VIEW(v), r.x, r.y, &r.x, &r.y);
        } else if (w->desktop) {
            desk_cell_rect(w, i, &r);
        } else {
            gtk_icon_view_get_cell_rect(GTK_ICON_VIEW(v), p, NULL, &r);
        }
        gtk_widget_translate_coordinates(v, w->window, r.x, r.y, &x, &y);
        g_printerr("cocon-files: item %d %s %d %d %d %d\n", i, name, ox + x, oy + y,
                   r.width, r.height);
        g_free(name);
        gtk_tree_path_free(p);
    }
}

static void status_later(Win *w) {
    if (!w->status_idle)
        w->status_idle = g_idle_add(status_update, w);
}

/* ---------- loading and monitoring ---------- */

static void row_update(Win *w, GFile *f, GFileInfo *info) {
    const char *name = g_file_info_get_name(info);
    GtkTreeIter *it = g_hash_table_lookup(w->rows, name), nit;
    if (!it) {
        gtk_list_store_insert_with_values(w->store, &nit, -1, COL_FILE, f, -1);
        it = g_memdup(&nit, sizeof nit);
        g_hash_table_insert(w->rows, g_strdup(name), it);
    }
    row_set(w, it, f, info);
    if (w->select_after && strcmp(w->select_after, name) == 0
        && select_name(w, name))
        g_clear_pointer(&w->select_after, g_free);
    status_later(w);
}

static void row_remove(Win *w, GFile *f) {
    char *name = g_file_get_basename(f);
    GtkTreeIter *it = name ? g_hash_table_lookup(w->rows, name) : NULL;
    if (it) {
        gtk_list_store_remove(w->store, it);
        g_hash_table_remove(w->rows, name);
        if (w->dk_sel && g_hash_table_remove(w->dk_sel, name))
            desk_sel_changed(w);
        status_later(w);
    }
    g_free(name);
}

/* Synchronous refresh, used right after our own rename / mkdir. */
static void row_refresh_now(Win *w, GFile *f) {
    GFileInfo *info = g_file_query_info(f, LOAD_ATTRS, G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if (info) {
        row_update(w, f, info);
        g_object_unref(info);
    }
}

typedef struct {
    guint win;
    GCancellable *cancel;
} Ref;

static void refresh_ready(GObject *src, GAsyncResult *res, gpointer data) {
    Ref *r = data;
    GFileInfo *info = g_file_query_info_finish(G_FILE(src), res, NULL);
    Win *w = win_by_id(r->win);
    if (info && w && !g_cancellable_is_cancelled(r->cancel))
        row_update(w, G_FILE(src), info);
    if (info)
        g_object_unref(info);
    g_object_unref(r->cancel);
    g_free(r);
}

static void row_refresh(Win *w, GFile *f) {
    Ref *r = g_new0(Ref, 1);
    r->win = w->id;
    r->cancel = g_object_ref(w->load_cancel);
    g_file_query_info_async(f, LOAD_ATTRS, G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT,
                            r->cancel, refresh_ready, r);
}

static void monitor_changed(GFileMonitor *m, GFile *f, GFile *other,
                            GFileMonitorEvent ev, Win *w) {
    (void)m;
    if (dbg()) {
        char *n = g_file_get_basename(f);
        g_printerr("cocon-files: monitor event %d on %s\n", ev, n);
        g_free(n);
    }
    gboolean self = g_file_equal(f, w->dir);
    switch (ev) {
    case G_FILE_MONITOR_EVENT_DELETED:
    case G_FILE_MONITOR_EVENT_MOVED_OUT:
    case G_FILE_MONITOR_EVENT_UNMOUNTED:
        if (self && w->desktop) {
            load_dir(w);
            return;
        }
        if (self) {
            GFile *p = g_file_get_parent(w->dir);
            if (!p)
                p = g_file_new_for_path(g_get_home_dir());
            win_open(w, p, FALSE);
            g_object_unref(p);
            return;
        }
        row_remove(w, f);
        break;
    case G_FILE_MONITOR_EVENT_RENAMED:
        row_remove(w, f);
        if (other)
            row_refresh(w, other);
        break;
    case G_FILE_MONITOR_EVENT_CREATED:
    case G_FILE_MONITOR_EVENT_MOVED_IN:
    case G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT:
    case G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED:
        if (!self)
            row_refresh(w, f);
        break;
    default:
        break;
    }
}

static void monitor_stop(Win *w) {
    if (!w->monitor)
        return;
    g_signal_handlers_disconnect_by_data(w->monitor, w);
    g_file_monitor_cancel(w->monitor);
    g_clear_object(&w->monitor);
}

static void apply_sort(Win *w) {
    GtkSortType o = cfg.sort_desc && !w->desktop ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING;
    if (w->store)
        gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(w->store),
                                             w->desktop ? SORT_NAME : cfg.sort, o);
    for (int i = 0; i < N_SORT && !w->desktop; i++) {
        gtk_tree_view_column_set_sort_indicator(w->cols[i], i == cfg.sort);
        gtk_tree_view_column_set_sort_order(w->cols[i], o);
    }
}

static void set_models(Win *w, GtkTreeModel *m) {
    if (w->desktop) {
        /* any change in the model is a redraw of the desktop. A filter
         * model signals row-changed only for rows a view holds a
         * reference on, and the desktop draws by hand: thumbnails (set
         * after the row came in) are caught on the store itself. */
        if (m) {
            GtkTreeModel *s = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(m));
            g_signal_handlers_disconnect_by_func(s, gtk_widget_queue_draw, w->desk);
            g_signal_connect_swapped(s, "row-changed", G_CALLBACK(gtk_widget_queue_draw), w->desk);
            g_signal_connect_swapped(m, "row-changed", G_CALLBACK(gtk_widget_queue_draw), w->desk);
            g_signal_connect_swapped(m, "row-inserted", G_CALLBACK(gtk_widget_queue_draw), w->desk);
            g_signal_connect_swapped(m, "row-deleted", G_CALLBACK(gtk_widget_queue_draw), w->desk);
            g_signal_connect_swapped(m, "rows-reordered", G_CALLBACK(gtk_widget_queue_draw), w->desk);
        }
        gtk_widget_queue_draw(w->desk);
        return;
    }
    gtk_icon_view_set_model(GTK_ICON_VIEW(w->icon_view), m);
    gtk_tree_view_set_model(GTK_TREE_VIEW(w->tree_view), m);
}

static void load_finish(Win *w, GError *err) {
    w->loading = FALSE;
    w->mounted = FALSE;
    if (w->load_timer) {
        g_source_remove(w->load_timer);
        w->load_timer = 0;
    }
    g_clear_pointer(&w->error, g_free);
    if (err)
        w->error = g_strdup(err->message);
    apply_sort(w);
    GtkTreeModel *old = w->filter;
    w->filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(w->store), NULL);
    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(w->filter),
                                           visible_fn, w, NULL);
    set_models(w, w->filter);
    if (old)
        g_object_unref(old);
    w->anchor = -1;

    if (!err) {
        w->monitor = g_file_monitor_directory(w->dir, G_FILE_MONITOR_WATCH_MOVES,
                                              NULL, NULL);
        if (w->monitor)
            g_signal_connect(w->monitor, "changed", G_CALLBACK(monitor_changed), w);
    }
    if ((!w->select_after || !select_name(w, w->select_after)) && !w->desktop) {
        GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(cur_view(w)));
        gtk_adjustment_set_value(a, gtk_adjustment_get_lower(a));
    }
    g_clear_pointer(&w->select_after, g_free);
    status_later(w);
}

static void next_ready(GObject *src, GAsyncResult *res, gpointer data) {
    GFileEnumerator *e = G_FILE_ENUMERATOR(src);
    GError *err = NULL;
    GList *l = g_file_enumerator_next_files_finish(e, res, &err);
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(err);
        files_free(l);
        g_object_unref(e);
        return;
    }
    Win *w = data;
    for (GList *i = l; i; i = i->next) {
        GFileInfo *info = i->data;
        GFile *f = g_file_enumerator_get_child(e, info);
        GtkTreeIter it;
        gtk_list_store_insert_with_values(w->store, &it, -1, COL_FILE, f, -1);
        g_hash_table_replace(w->rows, g_strdup(g_file_info_get_name(info)),
                             g_memdup(&it, sizeof it));
        row_set(w, &it, f, info);
        g_object_unref(f);
    }
    if (l && !err) {
        files_free(l);
        g_file_enumerator_next_files_async(e, 256, G_PRIORITY_DEFAULT,
                                           w->load_cancel, next_ready, w);
        return;
    }
    files_free(l);
    g_object_unref(e);
    load_finish(w, err);
    g_clear_error(&err);
}

static void enum_ready(GObject *src, GAsyncResult *res, gpointer data) {
    GError *err = NULL;
    GFileEnumerator *e = g_file_enumerate_children_finish(G_FILE(src), res, &err);
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(err);
        return;
    }
    Win *w = data;
    if (!e && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_NOT_MOUNTED) && !w->mounted) {
        g_error_free(err);
        remote_mount(w);
        return;
    }
    if (!e) {
        load_finish(w, err);
        g_error_free(err);
        return;
    }
    g_file_enumerator_next_files_async(e, 256, G_PRIORITY_DEFAULT,
                                       w->load_cancel, next_ready, w);
}

/* Slow folder: drop the old content and say we are loading. */
static gboolean load_slow(gpointer data) {
    Win *w = data;
    w->load_timer = 0;
    if (w->loading) {
        set_models(w, NULL);
        g_clear_object(&w->filter);
        status_later(w);
    }
    return G_SOURCE_REMOVE;
}

static void load_dir(Win *w) {
    if (w->load_cancel) {
        g_cancellable_cancel(w->load_cancel);
        g_object_unref(w->load_cancel);
    }
    w->load_cancel = g_cancellable_new();
    monitor_stop(w);
    if (w->store)
        g_object_unref(w->store);
    w->store = store_new();
    g_hash_table_remove_all(w->rows);
    w->loading = TRUE;
    if (w->load_timer)
        g_source_remove(w->load_timer);
    w->load_timer = g_timeout_add(250, load_slow, w);
    status_later(w);
    g_file_enumerate_children_async(w->dir, LOAD_ATTRS, G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT, w->load_cancel, enum_ready, w);
}

/* ---------- path bar and navigation ---------- */

static void pathbar_clicked(GtkButton *b, Win *w) {
    GFile *f = g_object_get_data(G_OBJECT(b), "cocon-file");
    if (f && !g_file_equal(f, w->dir))
        win_open(w, f, TRUE);
}

static void drop_setup(Win *w, GtkWidget *wid);

static GtkWidget *pathbar_button(Win *w, GFile *f, const char *label, const char *icon) {
    GtkWidget *b = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    if (icon)
        gtk_box_pack_start(GTK_BOX(box), gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU),
                           FALSE, FALSE, 0);
    if (label) {
        GtkWidget *l = gtk_label_new(label);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(l), 24);
        gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    }
    gtk_container_add(GTK_CONTAINER(b), box);
    gtk_widget_set_focus_on_click(b, FALSE);
    g_object_set_data_full(G_OBJECT(b), "cocon-file", g_object_ref(f), g_object_unref);
    g_signal_connect(b, "clicked", G_CALLBACK(pathbar_clicked), w);
    drop_setup(w, b);
    if (g_file_equal(f, w->dir))
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "current");
    gtk_box_pack_start(GTK_BOX(w->pathbar), b, FALSE, FALSE, 0);
    return b;
}

static void pathbar_rebuild(Win *w) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(w->pathbar));
    for (GList *l = kids; l; l = l->next)
        gtk_widget_destroy(l->data);
    g_list_free(kids);

    GList *chain = NULL;
    GFile *f = g_object_ref(w->trail);
    while (f) {
        chain = g_list_prepend(chain, f);
        if (is_home(f))
            break;
        f = g_file_get_parent(f);
    }
    int n = g_list_length(chain), i = 0, skip = n > 6 ? n - 4 : 0;
    for (GList *l = chain; l; l = l->next, i++) {
        GFile *c = l->data;
        if (skip && i > 0 && i < skip) {
            if (i == skip - 1)
                pathbar_button(w, c, "…", NULL);
            continue;
        }
        if (is_home(c)) {
            pathbar_button(w, c, _("Home"), "user-home-symbolic");
        } else if (!g_file_has_parent(c, NULL)) {
            if (in_trash(c))
                pathbar_button(w, c, _("Trash"), "user-trash-symbolic");
            else if (g_file_has_uri_scheme(c, "file"))
                pathbar_button(w, c, NULL, "drive-harddisk-symbolic");
            else {
                char *d = display_name(c);
                pathbar_button(w, c, d, NULL);
                g_free(d);
            }
        } else {
            char *d = display_name(c);
            pathbar_button(w, c, d, NULL);
            g_free(d);
        }
    }
    files_free(chain);
    gtk_widget_show_all(w->pathbar);
}

static void nav_update(Win *w) {
    gtk_widget_set_sensitive(w->back_btn, w->back != NULL);
    gtk_widget_set_sensitive(w->fwd_btn, w->fwd != NULL);
}

static void location_hide(Win *w) {
    gtk_style_context_remove_class(gtk_widget_get_style_context(w->location), "error");
    gtk_stack_set_visible_child_name(GTK_STACK(w->path_stack), "bar");
}

static void win_open(Win *w, GFile *dir, gboolean history) {
    g_object_ref(dir);
    if (w->dir && g_file_equal(dir, w->dir)) {
        g_object_unref(dir);
        load_dir(w);
        return;
    }
    if (w->dir) {
        if (history) {
            w->back = g_list_prepend(w->back, g_object_ref(w->dir));
            files_free(w->fwd);
            w->fwd = NULL;
        }
        /* going up: select the folder we come from */
        char *rel = g_file_get_relative_path(dir, w->dir);
        if (rel) {
            char *slash = strchr(rel, '/');
            if (slash)
                *slash = 0;
            g_free(w->select_after);
            w->select_after = rel;
        }
        g_object_unref(w->dir);
    }
    w->dir = dir;
    if (!w->trail || !(g_file_equal(w->trail, dir) || g_file_has_prefix(w->trail, dir))) {
        if (w->trail)
            g_object_unref(w->trail);
        w->trail = g_object_ref(dir);
    }
    char *title = display_name(dir);
    gtk_window_set_title(GTK_WINDOW(w->window), title);
    g_free(title);
    pathbar_rebuild(w);
    location_hide(w);
    nav_update(w);
    gtk_places_sidebar_set_location(GTK_PLACES_SIDEBAR(w->sidebar), dir);
    if (w->sidebar_bm)
        gtk_places_sidebar_set_location(GTK_PLACES_SIDEBAR(w->sidebar_bm), dir);
    usb_select(w);
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(w->search_bar), FALSE);
    if (dbg()) {
        char *p = g_file_get_parse_name(dir);
        g_printerr("cocon-files: %" G_GINT64_FORMAT " ms open %s\n", g_get_monotonic_time() / 1000, p);
        g_free(p);
    }
    load_dir(w);
}

static void go_back(Win *w) {
    if (!w->back)
        return;
    GFile *f = w->back->data;
    w->back = g_list_delete_link(w->back, w->back);
    w->fwd = g_list_prepend(w->fwd, g_object_ref(w->dir));
    win_open(w, f, FALSE);
    g_object_unref(f);
}

static void go_forward(Win *w) {
    if (!w->fwd)
        return;
    GFile *f = w->fwd->data;
    w->fwd = g_list_delete_link(w->fwd, w->fwd);
    w->back = g_list_prepend(w->back, g_object_ref(w->dir));
    win_open(w, f, FALSE);
    g_object_unref(f);
}

static void go_up(Win *w) {
    GFile *p = g_file_get_parent(w->dir);
    if (p) {
        win_open(w, p, TRUE);
        g_object_unref(p);
    }
}

static void go_home(Win *w) {
    GFile *h = g_file_new_for_path(g_get_home_dir());
    win_open(w, h, TRUE);
    g_object_unref(h);
}

/* ---------- servers (sftp://, ftp://: the gvfs backends) ----------
 * A folder that is not mounted yet gets mounted on open, GtkMountOperation
 * asks the password. gvfsd-sftp runs "ssh", which is dropbear's dbclient on
 * SliTaz without OpenSSH: dbclient asks about an unknown host key in its
 * own words and gvfs waits forever. So with dropbear we check the key
 * first (no tty, BatchMode): unknown -> show the fingerprint, accepted ->
 * "ssh -y" stores it in ~/.ssh/known_hosts; changed -> refuse. */

typedef struct {
    guint win;
    GFile *dir;
    char *user, *host, *port, *fp;
} Remote;

static void remote_free(Remote *r) {
    g_object_unref(r->dir);
    g_free(r->user);
    g_free(r->host);
    g_free(r->port);
    g_free(r->fp);
    g_free(r);
}

/* The window, when it still shows r->dir */
static Win *remote_win(Remote *r) {
    Win *w = win_by_id(r->win);
    return w && w->dir && g_file_equal(w->dir, r->dir) ? w : NULL;
}

static void remote_fail(Remote *r, const char *msg) {
    Win *w = remote_win(r);
    if (w) {
        GError *e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, msg);
        load_finish(w, e);
        g_error_free(e);
    }
    remote_free(r);
}

static void mount_done(GObject *src, GAsyncResult *res, gpointer data) {
    Remote *r = data;
    GError *e = NULL;
    if (!g_file_mount_enclosing_volume_finish(G_FILE(src), res, &e)
        && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED)) {
        remote_fail(r, g_error_matches(e, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED)
                       ? _("Not connected") : e->message);
        g_error_free(e);
        return;
    }
    g_clear_error(&e);
    Win *w = remote_win(r);
    if (w) {
        char *t = display_name(w->dir);
        gtk_window_set_title(GTK_WINDOW(w->window), t);
        g_free(t);
        pathbar_rebuild(w);
        w->mounted = TRUE;
        load_dir(w);
    }
    remote_free(r);
}

static void remote_do_mount(Remote *r) {
    Win *w = remote_win(r);
    if (!w) {
        remote_free(r);
        return;
    }
    GMountOperation *op = gtk_mount_operation_new(GTK_WINDOW(w->window));
    g_file_mount_enclosing_volume(r->dir, G_MOUNT_MOUNT_NONE, op, NULL, mount_done, r);
    g_object_unref(op);
}

/* sftp://[user@]host[:port]/... -> user, host, port (NULL when absent) */
static gboolean uri_server(GFile *f, char **user, char **host, char **port) {
    char *uri = g_file_get_uri(f), *p = strstr(uri, "://");
    *user = *host = *port = NULL;
    if (p) {
        p += 3;
        char *end = strchr(p, '/'), *at;
        if (end)
            *end = 0;
        if ((at = strrchr(p, '@'))) {
            *at = 0;
            *user = g_uri_unescape_string(p, NULL);
            p = at + 1;
        }
        char *colon = p[0] == '[' ? strstr(p, "]:") : strrchr(p, ':');
        if (colon) {
            if (p[0] == '[')
                colon++;
            *port = g_strdup(colon + 1);
            *colon = 0;
        }
        if (p[0] == '[') {
            p++;
            p[strcspn(p, "]")] = 0;
        }
        *host = g_uri_unescape_string(p, NULL);
    }
    g_free(uri);
    return *host && **host;
}

/* "ssh" is dbclient (dropbear): it says so on -V */
static gboolean ssh_is_dropbear(void) {
    static int r = -1;
    if (r < 0) {
        char *out = NULL, *err = NULL, *argv[] = { "ssh", "-V", NULL };
        r = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
                         NULL, NULL, &out, &err, NULL, NULL)
            && ((out && strstr(out, "Dropbear")) || (err && strstr(err, "Dropbear")));
        g_free(out);
        g_free(err);
    }
    return r;
}

/* Fingerprint dbclient prints: "(ssh-ed25519 fingerprint SHA256:...)" */
static char *key_fingerprint(const char *msg) {
    const char *p = msg ? strstr(msg, " fingerprint ") : NULL;
    if (!p)
        return NULL;
    const char *b = p;
    while (b > msg && b[-1] != '(' && b[-1] != '\n')
        b--;
    return g_strndup(b, strcspn(b, ")\n"));
}

static void setsid_child(gpointer d) {
    (void)d;
    setsid();       /* no controlling tty: dbclient may not ask there */
}

static void hostkey_run(Remote *r, gboolean accept, GAsyncReadyCallback cb) {
    /* stdin is /dev/null by default */
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE
                                                       | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_set_child_setup(l, setsid_child, NULL, NULL);
    GPtrArray *a = g_ptr_array_new();
    g_ptr_array_add(a, "ssh");
    if (accept)
        g_ptr_array_add(a, "-y");
    g_ptr_array_add(a, "-T");
    g_ptr_array_add(a, "-oBatchMode yes");
    if (r->port) {
        g_ptr_array_add(a, "-p");
        g_ptr_array_add(a, r->port);
    }
    if (r->user) {
        g_ptr_array_add(a, "-l");
        g_ptr_array_add(a, r->user);
    }
    g_ptr_array_add(a, r->host);
    g_ptr_array_add(a, "true");
    g_ptr_array_add(a, NULL);
    GError *e = NULL;
    GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)a->pdata, &e);
    g_ptr_array_free(a, TRUE);
    g_object_unref(l);
    if (!p) {       /* no ssh at all: gvfs will say it */
        g_error_free(e);
        remote_do_mount(r);
        return;
    }
    g_subprocess_communicate_utf8_async(p, NULL, NULL, cb, r);
    g_object_unref(p);
}

static void hostkey_accepted(GObject *src, GAsyncResult *res, gpointer data) {
    Remote *r = data;
    char *err = NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, NULL, &err, NULL);
    char *fp = key_fingerprint(err);
    g_free(err);
    if (!fp || strcmp(fp, r->fp)) {
        g_free(fp);
        remote_fail(r, _("The server key changed while connecting"));
        return;
    }
    g_free(fp);
    remote_do_mount(r);
}

static void hostkey_checked(GObject *src, GAsyncResult *res, gpointer data) {
    Remote *r = data;
    char *err = NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, NULL, &err, NULL);
    Win *w = remote_win(r);
    if (!w) {
        g_free(err);
        remote_free(r);
        return;
    }
    if (err && strstr(err, "host key mismatch")) {
        char *d = g_strdup_printf(_("The key of %s is not the one known: someone may be "
            "in between, or the server was reinstalled. If its administrator confirms "
            "a new key, remove the old line for %s from ~/.ssh/known_hosts."),
            r->host, r->host);
        error_dialog(GTK_WINDOW(w->window), _("The server key changed"), d);
        g_free(d);
        g_free(err);
        remote_fail(r, _("The server key changed"));
        return;
    }
    if (!err || !strstr(err, "not in the trusted hosts") || !(r->fp = key_fingerprint(err))) {
        g_free(err);    /* known key, or an error gvfs reports better */
        remote_do_mount(r);
        return;
    }
    g_free(err);
    char *msg = g_strdup_printf(_("First connection to %s"), r->host);
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(w->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", msg);
    g_free(msg);
    gtk_window_set_title(GTK_WINDOW(d), g_get_application_name());
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        _("The server identifies itself with this key:\n\n%s\n\n"
          "Connect if it is the one its administrator gave you. "
          "It is remembered for the next times."), r->fp);
    gtk_dialog_add_button(GTK_DIALOG(d), _("_Cancel"), GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(d), _("C_onnect"), GTK_RESPONSE_ACCEPT);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    gboolean ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
    gtk_widget_destroy(d);
    if (ok && remote_win(r))
        hostkey_run(r, TRUE, hostkey_accepted);
    else
        remote_fail(r, _("Not connected"));
}

static void remote_mount(Win *w) {
    Remote *r = g_new0(Remote, 1);
    r->win = w->id;
    r->dir = g_object_ref(w->dir);
    if (g_file_has_uri_scheme(r->dir, "sftp") && ssh_is_dropbear()
        && uri_server(r->dir, &r->user, &r->host, &r->port))
        hostkey_run(r, FALSE, hostkey_checked);
    else
        remote_do_mount(r);
}

/* Connect to Server: an address, sftp:// when none is given. Opening it
 * mounts it (see above). */
static void act_connect(Win *w) {
    static char *last;
    GtkWidget *d = gtk_dialog_new_with_buttons(_("Connect to Server"), GTK_WINDOW(w->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("_Cancel"), GTK_RESPONSE_CANCEL, _("C_onnect"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 6);
    GtkWidget *l = gtk_label_new_with_mnemonic(_("Server _address"));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), "sftp://user@host/folder");
    gtk_entry_set_width_chars(GTK_ENTRY(e), 40);
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), e);
    if (last)
        gtk_entry_set_text(GTK_ENTRY(e), last);
    GtkWidget *h = gtk_label_new(_("SSH servers (sftp://, the default) and ftp://. "
                                   "Add to Bookmarks (Ctrl+D) to come back later."));
    gtk_label_set_xalign(GTK_LABEL(h), 0);
    gtk_label_set_line_wrap(GTK_LABEL(h), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(h), 40);
    gtk_style_context_add_class(gtk_widget_get_style_context(h), "dim-label");
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
    gtk_widget_show_all(box);
    char *t = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT)
        t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(e))));
    gtk_widget_destroy(d);
    if (t && *t) {
        char *uri = strstr(t, "://") ? g_strdup(t) : g_strconcat("sftp://", t, NULL);
        g_free(last);
        last = g_strdup(t);
        GFile *f = g_file_new_for_uri(uri);
        if (g_file_is_native(f) || in_trash(f))
            error_dialog(GTK_WINDOW(w->window), _("Not a server address"), uri);
        else
            win_open(w, f, TRUE);
        g_object_unref(f);
        g_free(uri);
    }
    g_free(t);
}

/* Add to Bookmarks: the folder shown, in GTK's file (the sidebars follow) */
static void act_bookmark(Win *w) {
    if (!w->dir || in_trash(w->dir))
        return;
    char *path = g_build_filename(g_get_user_config_dir(), "gtk-3.0", "bookmarks", NULL);
    char *uri = g_file_get_uri(w->dir), *old = NULL;
    g_file_get_contents(path, &old, NULL, NULL);
    gboolean have = FALSE;
    char **lines = g_strsplit(old ? old : "", "\n", -1);
    for (char **l = lines; *l && !have; l++) {
        size_t n = strcspn(*l, " ");
        have = n == strlen(uri) && !strncmp(*l, uri, n);
    }
    g_strfreev(lines);
    if (!have) {
        char *dir = g_path_get_dirname(path);
        g_mkdir_with_parents(dir, 0700);
        g_free(dir);
        size_t n = old ? strlen(old) : 0;
        /* a server folder says where it is: "pankso on foyer" */
        char *label = NULL, *user = NULL, *host = NULL, *port = NULL;
        if (!g_file_is_native(w->dir) && uri_server(w->dir, &user, &host, &port)) {
            GFile *p = g_file_get_parent(w->dir);
            char *base = p ? g_file_get_basename(w->dir) : NULL;
            label = base ? g_strdup_printf(_("%s on %s"), base, host) : g_strdup(host);
            g_free(base);
            if (p)
                g_object_unref(p);
        }
        g_free(user);
        g_free(host);
        g_free(port);
        char *s = g_strconcat(old ? old : "", n && old[n - 1] != '\n' ? "\n" : "",
                              uri, label ? " " : "", label ? label : "", "\n", NULL);
        g_free(label);
        GError *e = NULL;
        if (!g_file_set_contents(path, s, -1, &e)) {
            error_dialog(GTK_WINDOW(w->window), _("Could not add the bookmark"), e->message);
            g_error_free(e);
        }
        g_free(s);
    }
    g_free(old);
    g_free(uri);
    g_free(path);
}

static void location_show(Win *w, const char *text) {
    GtkEntry *e = GTK_ENTRY(w->location);
    gtk_stack_set_visible_child_name(GTK_STACK(w->path_stack), "entry");
    if (text) {
        gtk_entry_set_text(e, text);
        gtk_widget_grab_focus(w->location);
        gtk_editable_set_position(GTK_EDITABLE(e), -1);
    } else {
        char *p = g_file_get_parse_name(w->dir);
        gtk_entry_set_text(e, p);
        g_free(p);
        gtk_widget_grab_focus(w->location);
    }
}

static void location_activate(GtkEntry *e, Win *w) {
    const char *t = gtk_entry_get_text(e);
    char *exp = t[0] == '~' ? g_strconcat(g_get_home_dir(), t + 1, NULL) : g_strdup(t);
    GFile *f;
    if (exp[0] == '/' || strstr(exp, "://"))
        f = g_file_parse_name(exp);
    else
        f = g_file_resolve_relative_path(w->dir, exp);
    g_free(exp);
    GFileType ft = g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, NULL);
    /* a server not mounted yet: opening it connects */
    if (ft == G_FILE_TYPE_UNKNOWN && !g_file_is_native(f) && !in_trash(f))
        ft = G_FILE_TYPE_DIRECTORY;
    if (ft == G_FILE_TYPE_DIRECTORY || ft == G_FILE_TYPE_MOUNTABLE) {
        location_hide(w);
        win_open(w, f, TRUE);
        gtk_widget_grab_focus(cur_view(w));
    } else if (ft != G_FILE_TYPE_UNKNOWN) {
        GFile *p = g_file_get_parent(f);
        location_hide(w);
        if (p) {
            win_open(w, p, TRUE);
            g_free(w->select_after);
            w->select_after = g_file_get_basename(f);
            g_object_unref(p);
        }
        gtk_widget_grab_focus(cur_view(w));
    } else {
        gtk_style_context_add_class(gtk_widget_get_style_context(w->location), "error");
    }
    g_object_unref(f);
}

static gboolean location_focus_out(GtkWidget *e, GdkEvent *ev, Win *w) {
    (void)e;
    (void)ev;
    location_hide(w);
    return FALSE;
}

/* ---------- archives ---------- */

/* Unpacked with what a base SliTaz has (busybox tar, unzip, cpio,
 * dpkg-deb, rpm2cpio): sh -c CMD, $1 archive, $2 new empty folder,
 * $3 name without the extension, $4 password. tar finds the compression itself.
 * A package (need "/") always gets a folder of its own. */
#define UNTAR "exec tar -xf \"$1\" -C \"$2\""
#define UNCPIO "cd \"$2\" && exec cpio -idm < \"$1\""
static const struct { const char *ext, *cmd, *need; } unpackers[] = {
    { ".tar", UNTAR, NULL }, { ".tar.gz", UNTAR, NULL }, { ".tgz", UNTAR, NULL },
    { ".tar.bz2", UNTAR, NULL }, { ".tbz2", UNTAR, NULL }, { ".tbz", UNTAR, NULL },
    { ".tar.xz", UNTAR, NULL }, { ".txz", UNTAR, NULL },
    { ".tar.lzma", UNTAR, NULL }, { ".tlz", UNTAR, NULL },
    { ".tar.zst", "zstd -dc \"$1\" | tar -xf - -C \"$2\"", "zstd" },
    /* unzip asks a password on /dev/tty, which we have none of: give it
     * one, empty first, and exit 82 tells it is wrong */
    { ".zip", "exec unzip -oq -P \"$4\" \"$1\" -d \"$2\"", NULL },
    { ".cpio", UNCPIO, NULL }, { ".tazpkg", UNCPIO, "/" },
    { ".cpio.gz", "cd \"$2\" && gunzip -c \"$1\" | cpio -idm", NULL },
    { ".deb", "exec dpkg-deb -x \"$1\" \"$2\"", "/" },
    { ".rpm", "cd \"$2\" && rpm2cpio \"$1\" | cpio -idm", "/" },
    { ".gz", "exec gunzip -c \"$1\" > \"$2/$3\"", NULL },
    { ".bz2", "exec bunzip2 -c \"$1\" > \"$2/$3\"", NULL },
    { ".xz", "exec unxz -c \"$1\" > \"$2/$3\"", NULL },
    { ".lzma", "exec unlzma -c \"$1\" > \"$2/$3\"", NULL },
    { ".zst", "exec zstd -dc \"$1\" > \"$2/$3\"", "zstd" },
};

/* The command for a file name (longest extension wins), NULL when it
 * is not an archive we can unpack; *ext is the matched extension. */
static const char *unpacker(const char *name, const char **ext, gboolean *pkg) {
    size_t n = strlen(name), best = 0;
    const char *cmd = NULL;
    for (guint i = 0; i < G_N_ELEMENTS(unpackers); i++) {
        size_t l = strlen(unpackers[i].ext);
        if (l <= best || n <= l || g_ascii_strcasecmp(name + n - l, unpackers[i].ext))
            continue;
        gboolean own = unpackers[i].need && unpackers[i].need[0] == '/';
        if (unpackers[i].need && !own) {
            char *p = g_find_program_in_path(unpackers[i].need);
            if (!p)
                continue;
            g_free(p);
        }
        best = l;
        cmd = unpackers[i].cmd;
        if (ext)
            *ext = unpackers[i].ext;
        if (pkg)
            *pkg = own;
    }
    return cmd;
}

static gboolean is_archive(GFile *f) {
    char *n = g_file_get_basename(f);
    gboolean r = g_file_is_native(f) && unpacker(n, NULL, NULL);
    g_free(n);
    return r;
}

/* New archives, made with what is there: busybox tar and gzip always,
 * xz, bzip2 and zip when installed. tar: the compression flag. */
static const struct { const char *ext, *tar, *need; } packers[] = {
    { ".tar.gz", "z", NULL }, { ".tar.xz", "J", "xz" },
    { ".tar.bz2", "j", "bzip2" }, { ".tar", "", NULL },
    { ".zip", NULL, "zip" },
};

static gboolean packer_ok(guint i) {
    char *p = packers[i].need ? g_find_program_in_path(packers[i].need) : NULL;
    g_free(p);
    return !packers[i].need || p;
}

/* ---------- launching ---------- */

static void launch_app(Win *w, GAppInfo *a, GList *files) {
    GdkAppLaunchContext *ctx = gdk_display_get_app_launch_context(
        gtk_widget_get_display(w->window));
    GError *e = NULL;
    if (!g_app_info_launch(a, files, G_APP_LAUNCH_CONTEXT(ctx), &e)) {
        error_dialog(GTK_WINDOW(w->window), _("Could not open the file"), e->message);
        g_error_free(e);
    }
    g_object_unref(ctx);
}

static void app_chooser(Win *w, GList *files) {
    GFileInfo *i = g_file_query_info(files->data, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                                     G_FILE_QUERY_INFO_NONE, NULL, NULL);
    GtkWidget *d = gtk_app_chooser_dialog_new(GTK_WINDOW(w->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, files->data);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        GAppInfo *a = gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(d));
        if (a) {
            if (i && g_file_info_get_content_type(i))
                g_app_info_set_as_last_used_for_type(a, g_file_info_get_content_type(i), NULL);
            launch_app(w, a, files);
            g_object_unref(a);
        }
    }
    gtk_widget_destroy(d);
    if (i)
        g_object_unref(i);
}

static gboolean is_binary(const char *ct) {
    return g_content_type_is_a(ct, "application/x-executable")
        || g_content_type_is_a(ct, "application/x-pie-executable")
        || g_content_type_is_a(ct, "application/x-sharedlib");
}

static void run_file(Win *w, const char *path) {
    char *dir = g_path_get_dirname(path);
    char *argv[] = { (char *)path, NULL };
    GError *e = NULL;
    if (!g_spawn_async(dir, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &e)) {
        error_dialog(GTK_WINDOW(w->window), _("Could not run the program"), e->message);
        g_error_free(e);
    }
    g_free(dir);
}

/* Executable text file: 0 cancel, 1 display, 2 run */
static int exec_prompt(Win *w, GFile *f) {
    char *n = display_name(f);
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(w->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_NONE, _("Run “%s” or display its content?"), n);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        "%s", _("This text file is executable."));
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Cancel"), 0, _("_Display"), 1,
                           _("_Run"), 2, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), 1);
    int r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    g_free(n);
    return r < 0 ? 0 : r;
}

/* Open non-folder files: desktop entries, executables, default apps. */
static void open_files(Win *w, GList *files) {
    GList *apps = NULL, *groups = NULL, *archives = NULL;
    for (GList *l = files; l; l = l->next) {
        GFile *f = l->data;
        GFileInfo *i = g_file_query_info(f, "standard::content-type,access::can-execute",
                                         G_FILE_QUERY_INFO_NONE, NULL, NULL);
        const char *ct = i ? g_file_info_get_content_type(i) : NULL;
        char *path = g_file_get_path(f);
        gboolean exec = i && path && g_file_info_get_attribute_boolean(i,
                            G_FILE_ATTRIBUTE_ACCESS_CAN_EXECUTE);
        GAppInfo *a = NULL;
        if (ct && path && g_content_type_is_a(ct, "application/x-desktop")) {
            GDesktopAppInfo *d = g_desktop_app_info_new_from_filename(path);
            if (d) {
                launch_app(w, G_APP_INFO(d), NULL);
                g_object_unref(d);
                goto next;
            }
        }
        if (exec && ct && is_binary(ct)) {
            run_file(w, path);
            goto next;
        }
        if (exec && ct && g_content_type_is_a(ct, "text/plain")) {
            int r = exec_prompt(w, f);
            if (r == 2)
                run_file(w, path);
            if (r != 1)
                goto next;
        }
        if (ct)
            a = g_app_info_get_default_for_type(ct, FALSE);
        if (!a && is_archive(f)) {      /* no archive manager: unpack */
            archives = g_list_append(archives, g_object_ref(f));
            goto next;
        }
        if (!a) {
            GList one = { f, NULL, NULL };
            app_chooser(w, &one);
            goto next;
        }
        GList *g = groups, *al = apps;
        for (; al; al = al->next, g = g->next)
            if (g_app_info_equal(al->data, a))
                break;
        if (al) {
            g->data = g_list_append(g->data, g_object_ref(f));
            g_object_unref(a);
        } else {
            apps = g_list_append(apps, a);
            groups = g_list_append(groups, g_list_append(NULL, g_object_ref(f)));
        }
    next:
        if (i)
            g_object_unref(i);
        g_free(path);
    }
    GList *g = groups;
    for (GList *al = apps; al; al = al->next, g = g->next) {
        launch_app(w, al->data, g->data);
        files_free(g->data);
    }
    g_list_free_full(apps, g_object_unref);
    g_list_free(groups);
    op_start(w, OP_EXTRACT, archives, NULL);
    files_free(archives);
}

static void activate_selection(Win *w, gboolean new_window) {
    GList *paths = sel_paths(w), *files = NULL;
    GFile *first_dir = NULL;
    for (GList *l = paths; l; l = l->next) {
        GtkTreeIter it;
        GFile *f;
        gboolean dir;
        gtk_tree_model_get_iter(w->filter, &it, l->data);
        gtk_tree_model_get(w->filter, &it, COL_FILE, &f, COL_IS_DIR, &dir, -1);
        if (dir && !new_window && !first_dir && !w->desktop) {
            first_dir = f;
        } else if (dir) {
            win_new(f);
            g_object_unref(f);
        } else {
            files = g_list_append(files, f);
        }
    }
    paths_free(paths);
    if (files)
        open_files(w, files);
    files_free(files);
    if (first_dir) {
        win_open(w, first_dir, TRUE);
        g_object_unref(first_dir);
    }
}

static void open_terminal(Win *w) {
    char *path = g_file_get_path(w->dir), **argv = NULL;
    GError *e = NULL;
    if (!path)
        path = g_strdup(g_get_home_dir());
    if (!g_shell_parse_argv(cfg.terminal, NULL, &argv, &e)
        || !g_spawn_async(path, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
        error_dialog(GTK_WINDOW(w->window), _("Could not open a terminal"), e->message);
        g_error_free(e);
    }
    g_strfreev(argv);
    g_free(path);
}

/* ---------- file operations (worker thread) ---------- */

typedef struct {
    OpKind kind;
    GList *src;
    GFile *dest;
    guint win;
    GCancellable *cancel;
    GMutex lock;
    GCond cond;
    int answer, all;
    GFile *conflict;
    gboolean conflict_dirs;
    char *password;         /* answer of op_password, owned by the caller */
    gboolean pw_wrong;
    goffset total, done, cur;
    int nitems, nitem;
    char *label, *error;
    int nerrors;
    GList *untrashable;
    GtkWidget *row, *row_label, *row_bar;
    guint timer;
    gint64 started;
} Op;

static void op_label(Op *op, GFile *f) {
    char *n = g_file_get_basename(f);
    g_mutex_lock(&op->lock);
    g_free(op->label);
    op->label = n;
    g_mutex_unlock(&op->lock);
}

static void op_error(Op *op, GFile *f, const GError *e) {
    if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    g_mutex_lock(&op->lock);
    op->nerrors++;
    if (!op->error) {
        char *n = g_file_get_parse_name(f);
        op->error = g_strdup_printf("%s\n%s", n, e->message);
        g_free(n);
    }
    g_mutex_unlock(&op->lock);
}

static gboolean op_ask_ui(gpointer data) {
    Op *op = data;
    char *name = g_file_get_basename(op->conflict);
    GFile *par = g_file_get_parent(op->conflict);
    char *pn = par ? g_file_get_parse_name(par) : g_strdup("");
    GtkWidget *d = gtk_message_dialog_new(parent_for(op->win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        op->conflict_dirs ? _("A folder named “%s” already exists")
                          : _("A file named “%s” already exists"), name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), _("in %s"), pn);
    GtkWidget *all = gtk_check_button_new_with_mnemonic(_("Apply to _all"));
    gtk_container_add(GTK_CONTAINER(gtk_message_dialog_get_message_area(
        GTK_MESSAGE_DIALOG(d))), all);
    gtk_widget_show(all);
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Cancel"), ANS_CANCEL, _("_Skip"), ANS_SKIP,
        _("_Keep Both"), ANS_RENAME,
        op->conflict_dirs ? _("_Merge") : _("_Replace"), ANS_REPLACE, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), ANS_RENAME);
    int r = gtk_dialog_run(GTK_DIALOG(d));
    if (r < ANS_SKIP || r > ANS_CANCEL)
        r = ANS_CANCEL;
    gboolean a = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(all));
    gtk_widget_destroy(d);
    g_free(name);
    g_free(pn);
    if (par)
        g_object_unref(par);
    g_mutex_lock(&op->lock);
    if (a && r != ANS_CANCEL)
        op->all = r;
    op->answer = r;
    g_cond_signal(&op->cond);
    g_mutex_unlock(&op->lock);
    return G_SOURCE_REMOVE;
}

static int op_ask(Op *op, GFile *dst, gboolean dirs) {
    if (op->all)
        return op->all;
    g_mutex_lock(&op->lock);
    op->answer = ANS_NONE;
    op->conflict = dst;
    op->conflict_dirs = dirs;
    g_idle_add(op_ask_ui, op);
    while (op->answer == ANS_NONE)
        g_cond_wait(&op->cond, &op->lock);
    int a = op->answer;
    g_mutex_unlock(&op->lock);
    if (a == ANS_CANCEL)
        g_cancellable_cancel(op->cancel);
    return a;
}

/* Password of an encrypted archive, asked from the op thread like a
 * conflict. NULL when the user cancels: that archive is skipped. */
static gboolean op_password_ui(gpointer data) {
    Op *op = data;
    char *name = g_file_get_basename(op->conflict);
    GtkWidget *d = gtk_message_dialog_new(parent_for(op->win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        op->pw_wrong ? _("Wrong password for “%s”") : _("“%s” is protected by a password"),
        name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d),
        _("Enter the password to extract it."));
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_container_add(GTK_CONTAINER(gtk_message_dialog_get_message_area(
        GTK_MESSAGE_DIALOG(d))), entry);
    gtk_widget_show(entry);
    gtk_dialog_add_buttons(GTK_DIALOG(d), _("_Skip"), ANS_SKIP, _("E_xtract"), ANS_REPLACE, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(d), ANS_REPLACE);
    int r = gtk_dialog_run(GTK_DIALOG(d));
    char *pw = r == ANS_REPLACE ? g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))) : NULL;
    gtk_widget_destroy(d);
    g_free(name);
    g_mutex_lock(&op->lock);
    op->password = pw;
    op->answer = ANS_SKIP;
    g_cond_signal(&op->cond);
    g_mutex_unlock(&op->lock);
    return G_SOURCE_REMOVE;
}

static char *op_password(Op *op, GFile *f, gboolean wrong) {
    g_mutex_lock(&op->lock);
    op->answer = ANS_NONE;
    op->conflict = f;
    op->pw_wrong = wrong;
    op->password = NULL;
    g_idle_add(op_password_ui, op);
    while (op->answer == ANS_NONE)
        g_cond_wait(&op->cond, &op->lock);
    char *pw = op->password;
    op->password = NULL;
    g_mutex_unlock(&op->lock);
    return pw;
}

static void op_progress(goffset cur, goffset total, gpointer data) {
    (void)total;
    ((Op *)data)->cur = cur;
}

static void scan_rec(Op *op, GFile *f) {
    GFileInfo *i = g_file_query_info(f, "standard::type,standard::size",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, op->cancel, NULL);
    if (!i)
        return;
    if (g_file_info_get_file_type(i) != G_FILE_TYPE_DIRECTORY) {
        op->total += g_file_info_get_size(i);
        g_object_unref(i);
        return;
    }
    g_object_unref(i);
    GFileEnumerator *en = g_file_enumerate_children(f, "standard::name,standard::type,standard::size",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, op->cancel, NULL);
    if (!en)
        return;
    GFileInfo *ci;
    while ((ci = g_file_enumerator_next_file(en, op->cancel, NULL))) {
        if (g_file_info_get_file_type(ci) == G_FILE_TYPE_DIRECTORY) {
            GFile *c = g_file_get_child(f, g_file_info_get_name(ci));
            scan_rec(op, c);
            g_object_unref(c);
        } else {
            op->total += g_file_info_get_size(ci);
        }
        g_object_unref(ci);
    }
    g_object_unref(en);
}

static gboolean delete_rec(Op *op, GFile *f) {
    GError *e = NULL;
    gboolean ok = TRUE;
    if (g_cancellable_is_cancelled(op->cancel))
        return FALSE;
    op_label(op, f);
    if (!in_trash(f) && g_file_query_file_type(f, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                               op->cancel) == G_FILE_TYPE_DIRECTORY) {
        GFileEnumerator *en = g_file_enumerate_children(f, "standard::name",
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, op->cancel, &e);
        if (!en) {
            op_error(op, f, e);
            g_error_free(e);
            return FALSE;
        }
        GFileInfo *ci;
        while ((ci = g_file_enumerator_next_file(en, op->cancel, NULL))) {
            GFile *c = g_file_get_child(f, g_file_info_get_name(ci));
            if (!delete_rec(op, c))
                ok = FALSE;
            g_object_unref(c);
            g_object_unref(ci);
        }
        g_object_unref(en);
    }
    if (ok && !g_file_delete(f, op->cancel, &e)) {
        op_error(op, f, e);
        g_error_free(e);
        ok = FALSE;
    }
    return ok;
}

/* Copy src to dst (recursive). Returns TRUE when everything was copied
 * (a skipped conflict counts as not copied, so a move keeps that source).
 * merge: dst folder may already exist. move: delete each source once copied. */
static gboolean copy_rec(Op *op, GFile *src, GFile *dst, gboolean merge, gboolean move) {
    GError *e = NULL;
    if (g_cancellable_is_cancelled(op->cancel))
        return FALSE;
    GFileInfo *info = g_file_query_info(src, "standard::type,standard::size,unix::mode",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, op->cancel, &e);
    if (!info) {
        op_error(op, src, e);
        g_error_free(e);
        return FALSE;
    }
    op_label(op, src);
    gboolean ok = TRUE;
    GFile *d = g_object_ref(dst);
    if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) {
        while (!g_file_make_directory(d, op->cancel, &e)) {
            gboolean exists = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_EXISTS);
            if (!exists) {
                op_error(op, src, e);
                g_clear_error(&e);
                ok = FALSE;
                goto out;
            }
            g_clear_error(&e);
            gboolean isdir = g_file_query_file_type(d, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                                                    NULL) == G_FILE_TYPE_DIRECTORY;
            int a = merge && isdir ? ANS_REPLACE : op_ask(op, d, isdir);
            if (a == ANS_REPLACE && isdir)
                break;
            if (a == ANS_RENAME || a == ANS_REPLACE) {
                /* replacing a file by a folder: keep both, never delete data here */
                GFile *p = g_file_get_parent(d);
                char *n = g_file_get_basename(d);
                GFile *u = unique_child(p, n);
                g_object_unref(p);
                g_free(n);
                g_object_unref(d);
                d = u;
                continue;
            }
            ok = FALSE;
            goto out;
        }
        GFileEnumerator *en = g_file_enumerate_children(src, "standard::name",
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, op->cancel, &e);
        if (!en) {
            op_error(op, src, e);
            g_clear_error(&e);
            ok = FALSE;
            goto out;
        }
        GFileInfo *ci;
        while (!g_cancellable_is_cancelled(op->cancel)
               && (ci = g_file_enumerator_next_file(en, op->cancel, NULL))) {
            GFile *c = g_file_get_child(src, g_file_info_get_name(ci));
            GFile *cd = g_file_get_child(d, g_file_info_get_name(ci));
            if (!copy_rec(op, c, cd, FALSE, move))
                ok = FALSE;
            g_object_unref(c);
            g_object_unref(cd);
            g_object_unref(ci);
        }
        g_object_unref(en);
        if (g_cancellable_is_cancelled(op->cancel))
            ok = FALSE;
        g_file_set_attribute_uint32(d, G_FILE_ATTRIBUTE_UNIX_MODE,
            g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_MODE),
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
        if (ok && move && !g_file_delete(src, op->cancel, &e)) {
            op_error(op, src, e);
            g_clear_error(&e);
        }
    } else {
        GFileCopyFlags fl = G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA;
        for (;;) {
            op->cur = 0;
            if (g_file_copy(src, d, fl, op->cancel, op_progress, op, &e))
                break;
            if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_EXISTS)
                && !(fl & G_FILE_COPY_OVERWRITE)) {
                g_clear_error(&e);
                int a = op_ask(op, d, FALSE);
                if (a == ANS_REPLACE) {
                    fl |= G_FILE_COPY_OVERWRITE;
                    continue;
                }
                if (a == ANS_RENAME) {
                    GFile *p = g_file_get_parent(d);
                    char *n = g_file_get_basename(d);
                    GFile *u = unique_child(p, n);
                    g_object_unref(p);
                    g_free(n);
                    g_object_unref(d);
                    d = u;
                    continue;
                }
                ok = FALSE;
                break;
            }
            op_error(op, src, e);
            g_clear_error(&e);
            ok = FALSE;
            break;
        }
        op->done += g_file_info_get_size(info);
        op->cur = 0;
        if (ok && move && !g_file_delete(src, op->cancel, &e)) {
            op_error(op, src, e);
            g_clear_error(&e);
        }
    }
out:
    g_object_unref(d);
    g_object_unref(info);
    return ok;
}

static void op_move_one(Op *op, GFile *s, GFile *dst) {
    GError *e = NULL;
    GFile *d = g_object_ref(dst);
    GFileCopyFlags fl = G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_NO_FALLBACK_FOR_MOVE;
    op_label(op, s);
    for (;;) {
        if (g_file_move(s, d, fl, op->cancel, NULL, NULL, &e))
            break;
        if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_EXISTS) && !(fl & G_FILE_COPY_OVERWRITE)) {
            g_clear_error(&e);
            gboolean dirs =
                g_file_query_file_type(s, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) == G_FILE_TYPE_DIRECTORY
                && g_file_query_file_type(d, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL) == G_FILE_TYPE_DIRECTORY;
            int a = op_ask(op, d, dirs);
            if (a == ANS_REPLACE && dirs) {
                scan_rec(op, s);
                copy_rec(op, s, d, TRUE, TRUE);
                break;
            }
            if (a == ANS_REPLACE) {
                fl |= G_FILE_COPY_OVERWRITE;
                continue;
            }
            if (a == ANS_RENAME) {
                char *n = g_file_get_basename(d);
                GFile *u = unique_child(op->dest, n);
                g_free(n);
                g_object_unref(d);
                d = u;
                continue;
            }
            break;
        }
        if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
            || g_error_matches(e, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE)) {
            /* other filesystem: copy, deleting each source once copied */
            g_clear_error(&e);
            scan_rec(op, s);
            copy_rec(op, s, d, FALSE, TRUE);
            break;
        }
        op_error(op, s, e);
        g_clear_error(&e);
        break;
    }
    g_object_unref(d);
}

static int rm_cb(const char *p, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st;
    (void)flag;
    (void)ftw;
    return remove(p);
}

static void own_group(gpointer data) {
    (void)data;
    setpgid(0, 0);
}

/* Extract an archive next to itself. It is unpacked in a hidden folder
 * first: a single top-level item then moves beside the archive, anything
 * else stays in a folder named after it. Nothing existing is replaced. */
static void extract_one(Op *op, GFile *s) {
    char *path = g_file_get_path(s), *name = g_file_get_basename(s), *err = NULL;
    gboolean pkg = FALSE;
    const char *ext = "", *cmd = unpacker(name, &ext, &pkg);
    GFile *parent = g_file_get_parent(s);
    char *pdir = parent ? g_file_get_path(parent) : NULL;
    GError *e = NULL;
    op_label(op, s);
    if (!path || !pdir || !cmd) {
        e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Cannot extract this file"));
        goto out;
    }
    char *stem = g_strndup(name, strlen(name) - strlen(ext));
    char *tmp = g_build_filename(pdir, ".cocon-extract-XXXXXX", NULL);
    if (!g_mkdtemp(tmp)) {
        e = g_error_new_literal(G_IO_ERROR, g_io_error_from_errno(errno), g_strerror(errno));
        goto out_tmp;
    }
    gboolean zip = !g_ascii_strcasecmp(ext, ".zip");
    char *pw = g_strdup("");
    for (;;) {
        gboolean badpw = FALSE;
        GSubprocessLauncher *l = g_subprocess_launcher_new(
            G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
        g_subprocess_launcher_set_child_setup(l, own_group, NULL, NULL);
        GSubprocess *p = g_subprocess_launcher_spawn(l, &e, "/bin/sh", "-c", cmd, "sh",
                                                     path, tmp, stem, pw, NULL);
        g_object_unref(l);
        if (p) {
            const char *id = g_subprocess_get_identifier(p);
            pid_t pid = id ? atoi(id) : 0;
            if (!g_subprocess_communicate_utf8(p, NULL, op->cancel, NULL, &err, &e) && pid > 0)
                kill(-pid, SIGTERM);    /* cancelled: the shell and its pipe */
            g_subprocess_wait(p, NULL, NULL);
            if (!e && !g_subprocess_get_successful(p)) {
                if (zip && g_subprocess_get_if_exited(p) &&
                    g_subprocess_get_exit_status(p) == 82) {
                    badpw = TRUE;       /* encrypted, no or wrong password */
                } else {
                    g_strstrip(err ? err : (err = g_strdup("")));
                    size_t n = strlen(err);
                    e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED,
                        n ? err + (n > 400 ? n - 400 : 0) : _("The operation failed"));
                }
            }
            g_object_unref(p);
        }
        if (!badpw)
            break;
        /* ask, then start again from an empty folder */
        g_clear_pointer(&err, g_free);
        gboolean wrong = *pw != '\0';
        memset(pw, 0, strlen(pw));
        g_free(pw);
        pw = op_password(op, s, wrong);
        if (!pw) {      /* skipped: no error shown */
            e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_CANCELLED, "");
            break;
        }
        nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
        if (g_mkdir(tmp, 0700) < 0) {
            e = g_error_new_literal(G_IO_ERROR, g_io_error_from_errno(errno), g_strerror(errno));
            break;
        }
    }
    if (pw) {
        memset(pw, 0, strlen(pw));
        g_free(pw);
    }
    if (e) {
        nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
        goto out_tmp;
    }
    /* one item, and its name is free: beside the archive */
    GDir *d = g_dir_open(tmp, 0, NULL);
    char *only = NULL;
    int n = 0;
    for (const char *c; d && (c = g_dir_read_name(d)); n++)
        if (!only)
            only = g_strdup(c);
    if (d)
        g_dir_close(d);
    char *to = NULL;
    if (n == 1 && !pkg) {
        char *from = g_build_filename(tmp, only, NULL);
        to = g_build_filename(pdir, only, NULL);
        if (!g_file_test(to, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK) &&
            rename(from, to) == 0)
            rmdir(tmp);
        else
            n = 2;
        g_free(from);
    }
    if (n != 1 || pkg) {
        g_free(to);
        to = g_build_filename(pdir, stem, NULL);
        for (int i = 2; g_file_test(to, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK); i++) {
            g_free(to);
            char *t = g_strdup_printf("%s (%d)", stem, i);
            to = g_build_filename(pdir, t, NULL);
            g_free(t);
        }
        if (n == 0)
            rmdir(tmp);
        else if (rename(tmp, to) == 0)
            chmod(to, 0755);
        else
            e = g_error_new_literal(G_IO_ERROR, g_io_error_from_errno(errno), g_strerror(errno));
    }
    g_free(to);
    g_free(only);
out_tmp:
    g_free(tmp);
    g_free(stem);
out:
    if (e) {
        op_error(op, s, e);
        g_error_free(e);
    }
    if (parent)
        g_object_unref(parent);
    g_free(err);
    g_free(pdir);
    g_free(name);
    g_free(path);
}

/* One archive (op->dest) of all the items, which share their folder.
 * It is written in a hidden folder first: a cancelled or failed run
 * leaves nothing behind, and the name only shows up once complete. */
static void compress_all(Op *op) {
    char *arc = g_file_get_path(op->dest), *name = g_file_get_basename(op->dest);
    GFile *parent = g_file_get_parent(op->src->data);
    char *dir = parent ? g_file_get_path(parent) : NULL, *err = NULL;
    char *adir = arc ? g_path_get_dirname(arc) : NULL, *tmp = NULL, *tarc = NULL;
    GError *e = NULL;
    int fmt = -1;
    op_label(op, op->dest);
    for (guint i = 0; i < G_N_ELEMENTS(packers); i++)
        if (g_str_has_suffix(name, packers[i].ext))
            fmt = i;
    if (!arc || !dir || fmt < 0) {
        e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("The operation failed"));
        goto out;
    }
    tmp = g_build_filename(adir, ".cocon-archive-XXXXXX", NULL);
    if (!g_mkdtemp(tmp)) {
        e = g_error_new_literal(G_IO_ERROR, g_io_error_from_errno(errno), g_strerror(errno));
        goto out;
    }
    tarc = g_build_filename(tmp, name, NULL);
    GPtrArray *av = g_ptr_array_new_with_free_func(g_free);
    GSubprocessLauncher *l = g_subprocess_launcher_new(
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_set_child_setup(l, own_group, NULL, NULL);
    g_subprocess_launcher_set_cwd(l, dir);
    if (packers[fmt].tar) {
        g_ptr_array_add(av, g_strdup("tar"));
        g_ptr_array_add(av, g_strdup_printf("-c%sf", packers[fmt].tar));
    } else {
        g_ptr_array_add(av, g_strdup("zip"));
        g_ptr_array_add(av, g_strdup("-rqy"));      /* links stay links */
    }
    g_ptr_array_add(av, g_strdup(tarc));
    g_ptr_array_add(av, g_strdup("--"));
    for (GList *s = op->src; s; s = s->next)
        g_ptr_array_add(av, g_file_get_basename(s->data));
    g_ptr_array_add(av, NULL);
    GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char * const *)av->pdata, &e);
    g_object_unref(l);
    g_ptr_array_free(av, TRUE);
    if (p) {
        const char *id = g_subprocess_get_identifier(p);
        pid_t pid = id ? atoi(id) : 0;
        if (!g_subprocess_communicate_utf8(p, NULL, op->cancel, NULL, &err, &e) && pid > 0)
            kill(-pid, SIGTERM);        /* cancelled: tar and its compressor */
        g_subprocess_wait(p, NULL, NULL);
        if (!e && !g_subprocess_get_successful(p)) {
            g_strstrip(err ? err : (err = g_strdup("")));
            size_t n = strlen(err);
            e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED,
                n ? err + (n > 400 ? n - 400 : 0) : _("The operation failed"));
        }
        g_object_unref(p);
    }
    if (!e && g_file_test(arc, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK))
        e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_EXISTS, g_strerror(EEXIST));
    if (!e && rename(tarc, arc) < 0)
        e = g_error_new_literal(G_IO_ERROR, g_io_error_from_errno(errno), g_strerror(errno));
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
out:
    if (e) {
        op_error(op, op->dest, e);
        g_error_free(e);
    }
    if (parent)
        g_object_unref(parent);
    g_free(err);
    g_free(tarc);
    g_free(tmp);
    g_free(adir);
    g_free(dir);
    g_free(name);
    g_free(arc);
}

static gboolean op_done(gpointer data);

static gpointer op_thread(gpointer data) {
    Op *op = data;
    op->nitems = g_list_length(op->src);
    if (op->kind == OP_COMPRESS) {      /* one run for the whole list */
        compress_all(op);
        g_idle_add(op_done, op);
        return NULL;
    }
    if (op->kind == OP_COPY)
        for (GList *l = op->src; l; l = l->next)
            scan_rec(op, l->data);
    for (GList *l = op->src; l && !g_cancellable_is_cancelled(op->cancel);
         l = l->next, op->nitem++) {
        GFile *s = l->data, *d = NULL, *p;
        GError *e = NULL;
        char *name = g_file_get_basename(s);
        if (op->dest)
            d = g_file_get_child(op->dest, name);
        switch (op->kind) {
        case OP_TRASH:
            op_label(op, s);
            if (!g_file_trash(s, op->cancel, &e)) {
                /* glib < 2.60 reports "Unable to find or create trash
                 * directory" (read-only or root-owned mount) as FAILED */
                if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
                    || g_error_matches(e, G_IO_ERROR, G_IO_ERROR_FAILED))
                    op->untrashable = g_list_append(op->untrashable, g_object_ref(s));
                else
                    op_error(op, s, e);
                g_clear_error(&e);
            }
            break;
        case OP_DELETE:
            delete_rec(op, s);
            break;
        case OP_EXTRACT:
            extract_one(op, s);
            break;
        case OP_COMPRESS:       /* done above */
            break;
        case OP_COPY:
            p = g_file_get_parent(s);
            if (p && g_file_equal(p, op->dest)) {
                g_object_unref(d);
                d = unique_child(op->dest, name);
            }
            if (p)
                g_object_unref(p);
            if (g_file_equal(d, s) || g_file_has_prefix(d, s)) {
                e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                                        _("Cannot copy a folder into itself"));
                op_error(op, s, e);
                g_clear_error(&e);
            } else {
                copy_rec(op, s, d, FALSE, FALSE);
            }
            break;
        case OP_MOVE:
            if (g_file_equal(d, s))
                break;
            if (g_file_has_prefix(d, s)) {
                e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                                        _("Cannot move a folder into itself"));
                op_error(op, s, e);
                g_clear_error(&e);
                break;
            }
            op_move_one(op, s, d);
            break;
        case OP_LINK: {
            char *target = g_file_get_path(s);
            if (!target)
                target = g_file_get_uri(s);
            if (g_file_query_exists(d, NULL)) {
                g_object_unref(d);
                d = unique_child(op->dest, name);
            }
            op_label(op, s);
            if (!g_file_make_symbolic_link(d, target, op->cancel, &e)) {
                op_error(op, s, e);
                g_clear_error(&e);
            }
            g_free(target);
            break;
        }
        }
        if (d)
            g_object_unref(d);
        g_free(name);
    }
    g_idle_add(op_done, op);
    return NULL;
}

static void op_cancel_clicked(GtkButton *b, Op *op) {
    (void)b;
    g_cancellable_cancel(op->cancel);
}

static gboolean op_tick(gpointer data) {
    Op *op = data;
    Win *w = win_by_id(op->win);
    if (!op->row && w && w->ops_box && g_get_monotonic_time() - op->started > 500000) {
        op->row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        op->row_label = gtk_label_new("");
        gtk_label_set_ellipsize(GTK_LABEL(op->row_label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_xalign(GTK_LABEL(op->row_label), 0);
        gtk_widget_set_hexpand(op->row_label, TRUE);
        op->row_bar = gtk_progress_bar_new();
        gtk_widget_set_size_request(op->row_bar, 160, -1);
        gtk_widget_set_valign(op->row_bar, GTK_ALIGN_CENTER);
        GtkWidget *b = gtk_button_new_from_icon_name("process-stop-symbolic", GTK_ICON_SIZE_MENU);
        gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
        gtk_widget_set_tooltip_text(b, _("Cancel"));
        g_signal_connect(b, "clicked", G_CALLBACK(op_cancel_clicked), op);
        gtk_box_pack_start(GTK_BOX(op->row), op->row_label, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(op->row), op->row_bar, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(op->row), b, FALSE, FALSE, 0);
        g_object_add_weak_pointer(G_OBJECT(op->row), (gpointer *)&op->row);
        gtk_box_pack_start(GTK_BOX(w->ops_box), op->row, FALSE, FALSE, 0);
        gtk_widget_show_all(w->ops_box);
    }
    if (op->row) {
        g_mutex_lock(&op->lock);
        char *t = g_strdup_printf("%s “%s”", _(op_verbs[op->kind]), op->label ? op->label : "");
        g_mutex_unlock(&op->lock);
        gtk_label_set_text(GTK_LABEL(op->row_label), t);
        g_free(t);
        double f = op->total > 0 ? (double)(op->done + op->cur) / op->total
                 : op->nitems ? (double)op->nitem / op->nitems : 0;
        if (op->kind == OP_EXTRACT || op->kind == OP_COMPRESS)  /* no size to follow */
            gtk_progress_bar_pulse(GTK_PROGRESS_BAR(op->row_bar));
        else
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(op->row_bar), CLAMP(f, 0, 1));
    }
    return G_SOURCE_CONTINUE;
}

static gboolean op_done(gpointer data) {
    Op *op = data;
    if (dbg())
        g_printerr("cocon-files: op done, %d error(s), %d untrashable\n", op->nerrors,
                   g_list_length(op->untrashable));
    g_source_remove(op->timer);
    if (op->row) {
        GtkWidget *box = gtk_widget_get_parent(op->row);
        gtk_widget_destroy(op->row);
        GList *k = gtk_container_get_children(GTK_CONTAINER(box));
        if (!k)
            gtk_widget_hide(box);
        g_list_free(k);
    }
    GtkWindow *par = parent_for(op->win);
    if (op->error) {
        char *msg = op->nerrors > 1
            ? g_strdup_printf(ngettext("%d error during the operation",
                                       "%d errors during the operation", op->nerrors),
                              op->nerrors)
            : g_strdup(_("The operation failed"));
        error_dialog(par, msg, op->error);
        g_free(msg);
    }
    if (op->untrashable) {
        int n = g_list_length(op->untrashable);
        char *msg = g_strdup_printf(ngettext(
            "%d item cannot be moved to the trash. Delete it permanently?",
            "%d items cannot be moved to the trash. Delete them permanently?", n), n);
        if (confirm(par, msg, _("Deleted items cannot be recovered."), _("_Delete")))
            op_start(win_by_id(op->win), OP_DELETE, op->untrashable, NULL);
        g_free(msg);
        files_free(op->untrashable);
    }
    files_free(op->src);
    if (op->dest)
        g_object_unref(op->dest);
    g_object_unref(op->cancel);
    g_mutex_clear(&op->lock);
    g_cond_clear(&op->cond);
    g_free(op->label);
    g_free(op->error);
    g_free(op);
    return G_SOURCE_REMOVE;
}

static void op_start(Win *w, OpKind kind, GList *files, GFile *dest) {
    if (!files)
        return;
    if (kind == OP_MOVE && in_trash(dest))
        kind = OP_TRASH;
    Op *op = g_new0(Op, 1);
    op->kind = kind;
    op->src = g_list_copy_deep(files, (GCopyFunc)g_object_ref, NULL);
    op->dest = dest && kind != OP_TRASH && kind != OP_DELETE ? g_object_ref(dest) : NULL;
    op->win = w ? w->id : 0;
    op->cancel = g_cancellable_new();
    op->started = g_get_monotonic_time();
    g_mutex_init(&op->lock);
    g_cond_init(&op->cond);
    op->timer = g_timeout_add(150, op_tick, op);
    if (dbg())
        g_printerr("cocon-files: op %s, %d item(s)\n", op_verbs[kind], g_list_length(files));
    g_thread_unref(g_thread_new("cocon-files-op", op_thread, op));
}

static void delete_files(Win *w, GList *files, gboolean permanent) {
    if (!files)
        return;
    if (!permanent && !in_trash(w->dir)) {
        op_start(w, OP_TRASH, files, NULL);
        return;
    }
    int n = g_list_length(files);
    char *dn = display_name(files->data);
    char *msg = n == 1 ? g_strdup_printf(_("Permanently delete “%s”?"), dn)
        : g_strdup_printf(ngettext("Permanently delete %d item?",
                                   "Permanently delete %d items?", n), n);
    if (confirm(GTK_WINDOW(w->window), msg, _("Deleted items cannot be recovered."),
                _("_Delete")))
        op_start(w, OP_DELETE, files, NULL);
    g_free(msg);
    g_free(dn);
}

static void restore_files(Win *w, GList *files) {
    for (GList *l = files; l; l = l->next) {
        GError *e = NULL;
        GFileInfo *i = g_file_query_info(l->data, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH,
                                         G_FILE_QUERY_INFO_NONE, NULL, NULL);
        const char *orig = i ? g_file_info_get_attribute_byte_string(i,
                                   G_FILE_ATTRIBUTE_TRASH_ORIG_PATH) : NULL;
        if (orig) {
            GFile *dst = g_file_new_for_path(orig), *p = g_file_get_parent(dst);
            if (p)
                g_file_make_directory_with_parents(p, NULL, NULL);
            if (!g_file_move(l->data, dst, G_FILE_COPY_NOFOLLOW_SYMLINKS, NULL, NULL, NULL, &e)) {
                error_dialog(GTK_WINDOW(w->window), _("Could not restore the item"), e->message);
                g_error_free(e);
            }
            g_object_unref(dst);
            if (p)
                g_object_unref(p);
        }
        if (i)
            g_object_unref(i);
    }
}

static void empty_trash(Win *w) {
    GFile *t = g_file_new_for_uri("trash:///");
    GFileEnumerator *en = g_file_enumerate_children(t, "standard::name",
        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    GList *files = NULL;
    GFileInfo *ci;
    while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) {
        files = g_list_prepend(files, g_file_get_child(t, g_file_info_get_name(ci)));
        g_object_unref(ci);
    }
    if (en)
        g_object_unref(en);
    if (files && confirm(GTK_WINDOW(w->window), _("Empty the trash?"),
                         _("Deleted items cannot be recovered."), _("_Empty Trash")))
        op_start(w, OP_DELETE, files, NULL);
    files_free(files);
    g_object_unref(t);
}

/* ---------- clipboard (x-special/gnome-copied-files, like pcmanfm) ---------- */

static void clip_get(GtkClipboard *cb, GtkSelectionData *sd, guint info, gpointer data) {
    (void)cb;
    (void)data;
    GString *s = g_string_new(info == 0 ? (clip_cut ? "cut" : "copy") : NULL);
    int n = g_list_length(clip_files), i = 0;
    char **uris = g_new0(char *, n + 1);
    for (GList *l = clip_files; l; l = l->next, i++) {
        uris[i] = g_file_get_uri(l->data);
        if (info == 0) {
            g_string_append_c(s, '\n');
            g_string_append(s, uris[i]);
        } else if (info == 2) {
            char *p = g_file_get_parse_name(l->data);
            if (i)
                g_string_append_c(s, '\n');
            g_string_append(s, p);
            g_free(p);
        }
    }
    if (info == 0)
        gtk_selection_data_set(sd, atom_gnome, 8, (guchar *)s->str, s->len);
    else if (info == 1)
        gtk_selection_data_set_uris(sd, uris);
    else
        gtk_selection_data_set_text(sd, s->str, -1);
    g_strfreev(uris);
    g_string_free(s, TRUE);
}

static void clip_clear(GtkClipboard *cb, gpointer data) {
    (void)cb;
    (void)data;
    files_free(clip_files);
    clip_files = NULL;
}

static void clip_set(Win *w, gboolean cut) {
    GList *files = sel_files(w);
    if (!files)
        return;
    GtkTargetList *tl = gtk_target_list_new(NULL, 0);
    int n;
    gtk_target_list_add(tl, atom_gnome, 0, 0);
    gtk_target_list_add_uri_targets(tl, 1);
    gtk_target_list_add_text_targets(tl, 2);
    GtkTargetEntry *t = gtk_target_table_new_from_list(tl, &n);
    gtk_clipboard_set_with_data(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), t, n,
                                clip_get, clip_clear, NULL);
    clip_files = files;
    clip_cut = cut;
    gtk_target_table_free(t, n);
    gtk_target_list_unref(tl);
}

typedef struct {
    guint win;
    GFile *dest;
} Paste;

static void paste_free(Paste *p) {
    g_object_unref(p->dest);
    g_free(p);
}

static void paste_run(Paste *p, GList *files, gboolean cut) {
    Win *w = win_by_id(p->win);
    if (w && files)
        op_start(w, cut ? OP_MOVE : OP_COPY, files, p->dest);
    if (cut && clip_files)
        gtk_clipboard_clear(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD));
    paste_free(p);
}

static void paste_text_cb(GtkClipboard *cb, const char *text, gpointer data) {
    (void)cb;
    GList *files = NULL;
    char **lines = text ? g_strsplit(text, "\n", -1) : NULL;
    for (int i = 0; lines && lines[i]; i++) {
        char *l = g_strstrip(lines[i]);
        if (l[0] == '/' || g_str_has_prefix(l, "file://")) {
            GFile *f = l[0] == '/' ? g_file_new_for_path(l) : g_file_new_for_uri(l);
            if (g_file_query_exists(f, NULL))
                files = g_list_append(files, f);
            else
                g_object_unref(f);
        }
    }
    g_strfreev(lines);
    paste_run(data, files, FALSE);
    files_free(files);
}

/* uris belongs to GTK, freed after we return. xfreerdp 2.0 answers
 * text/uri-list with a raw Windows file descriptor: skip what is no URI. */
static void paste_uris_cb(GtkClipboard *cb, char **uris, gpointer data) {
    if (!uris || !uris[0]) {
        gtk_clipboard_request_text(cb, paste_text_cb, data);
        return;
    }
    GList *files = NULL;
    for (int i = 0; uris[i]; i++) {
        char *scheme = g_uri_parse_scheme(uris[i]);
        if (scheme)
            files = g_list_append(files, g_file_new_for_uri(uris[i]));
        g_free(scheme);
    }
    paste_run(data, files, FALSE);
    files_free(files);
}

static void paste_gnome_cb(GtkClipboard *cb, GtkSelectionData *sd, gpointer data) {
    int len = gtk_selection_data_get_length(sd);
    if (len <= 0) {
        gtk_clipboard_request_uris(cb, paste_uris_cb, data);
        return;
    }
    char *s = g_strndup((const char *)gtk_selection_data_get_data(sd), len);
    char **lines = g_strsplit(s, "\n", -1);
    GList *files = NULL;
    for (int i = 1; lines[i]; i++)
        if (*g_strstrip(lines[i]))
            files = g_list_append(files, g_file_new_for_uri(lines[i]));
    gboolean cut = strcmp(g_strstrip(lines[0]), "cut") == 0;
    g_strfreev(lines);
    g_free(s);
    paste_run(data, files, cut);
    files_free(files);
}

static void paste_into(Win *w, GFile *dest) {
    if (!dest || in_trash(dest))
        return;
    Paste *p = g_new0(Paste, 1);
    p->win = w->id;
    p->dest = g_object_ref(dest);
    gtk_clipboard_request_contents(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),
                                   atom_gnome, paste_gnome_cb, p);
}

/* ---------- rename / new folder / new file popover ---------- */

enum { MK_NONE, MK_DIR, MK_FILE };  /* rename, or what to create */

typedef struct {
    Win *w;
    GFile *file;
    GtkWidget *pop, *entry, *err;
    int mk;
    gboolean is_dir;
    char *orig;
} Ren;

static void ren_free(gpointer data) {
    Ren *r = data;
    if (r->file)
        g_object_unref(r->file);
    g_free(r->orig);
    g_free(r);
}

static gboolean destroy_idle(gpointer data) {
    gtk_widget_destroy(data);
    return G_SOURCE_REMOVE;
}

static void pop_closed(GtkPopover *p) {
    g_idle_add(destroy_idle, p);
}

static void ren_error(Ren *r, const char *msg) {
    gtk_label_set_text(GTK_LABEL(r->err), msg);
    gtk_widget_show(r->err);
}

static void ren_commit(Ren *r) {
    char *n = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(r->entry))));
    GError *e = NULL;
    Win *w = r->w;
    if (!*n || strcmp(n, ".") == 0 || strcmp(n, "..") == 0) {
        ren_error(r, _("Please enter a valid name."));
    } else if (strchr(n, '/')) {
        ren_error(r, _("Names cannot contain “/”."));
    } else if (r->mk == MK_NONE && strcmp(n, r->orig) == 0) {
        gtk_popover_popdown(GTK_POPOVER(r->pop));
    } else {
        GFile *dst = g_file_get_child(w->dir, n);
        if (g_file_query_exists(dst, NULL)) {
            char *m = g_strdup_printf(_("“%s” already exists."), n);
            ren_error(r, m);
            g_free(m);
        } else if (r->mk != MK_NONE) {
            GFileOutputStream *out = NULL;
            gboolean ok = r->mk == MK_DIR ?
                g_file_make_directory(dst, NULL, &e) :
                (out = g_file_create(dst, G_FILE_CREATE_NONE, NULL, &e)) != NULL;
            if (out) {
                g_output_stream_close(G_OUTPUT_STREAM(out), NULL, NULL);
                g_object_unref(out);
            }
            if (ok) {
                g_free(w->select_after);
                w->select_after = g_strdup(n);
                row_refresh_now(w, dst);
                gtk_popover_popdown(GTK_POPOVER(r->pop));
            } else {
                ren_error(r, e->message);
            }
        } else {
            GFile *res = g_file_set_display_name(r->file, n, NULL, &e);
            if (res) {
                row_remove(w, r->file);
                g_free(w->select_after);
                w->select_after = g_file_get_basename(res);
                row_refresh_now(w, res);
                g_object_unref(res);
                gtk_popover_popdown(GTK_POPOVER(r->pop));
            } else {
                ren_error(r, e->message);
            }
        }
        g_clear_error(&e);
        g_object_unref(dst);
    }
    g_free(n);
}

/* Select the name without its extension (GTK selects all on focus,
 * and again when the popover maps: apply now and once idle). */
static void ren_select(Ren *r) {
    const char *t = gtk_entry_get_text(GTK_ENTRY(r->entry));
    const char *dot = r->is_dir ? NULL : strrchr(t, '.');
    int end = dot && dot != t ? (int)g_utf8_pointer_to_offset(t, dot) : -1;
    gtk_editable_select_region(GTK_EDITABLE(r->entry), 0, end);
}

static gboolean ren_select_idle(gpointer data) {
    GtkWidget *pop = data;
    Ren *r = g_object_get_data(G_OBJECT(pop), "cocon-ren");
    if (r && gtk_widget_get_mapped(pop))
        ren_select(r);
    g_object_unref(pop);
    return G_SOURCE_REMOVE;
}

/* A popover of the view pointing to the item at p, or to where a new
 * one will most likely land. */
static GtkWidget *item_popover(Win *w, GtkTreePath *p) {
    GtkWidget *view = cur_view(w);
    GdkRectangle rect;
    if (p && w->list) {
        gtk_tree_view_get_cell_area(GTK_TREE_VIEW(view), p, w->cols[SORT_NAME], &rect);
        gtk_tree_view_convert_bin_window_to_widget_coords(GTK_TREE_VIEW(view),
            rect.x, rect.y, &rect.x, &rect.y);
        rect.width = MIN(rect.width, 240);
    } else if (p && w->desktop) {
        desk_cell_rect(w, gtk_tree_path_get_indices(p)[0], &rect);
    } else if (p) {
        gtk_icon_view_get_cell_rect(GTK_ICON_VIEW(view), p, NULL, &rect);
    } else if (w->desktop) {
        desk_cell_rect(w, w->filter ? gtk_tree_model_iter_n_children(w->filter, NULL) : 0, &rect);
    } else {
        rect.x = gtk_widget_get_allocated_width(view) / 2;
        rect.y = 24;
        rect.width = rect.height = 1;
    }
    GtkWidget *pop = gtk_popover_new(view);
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
    gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
    return pop;
}

static void rename_popover(Win *w, GtkTreePath *p, GFile *file, const char *name,
                           int mk, gboolean is_dir) {
    GtkWidget *pop = item_popover(w, p);
    Ren *r = g_new0(Ren, 1);
    r->w = w;
    r->file = file ? g_object_ref(file) : NULL;
    r->mk = mk;
    r->is_dir = is_dir || mk == MK_DIR;
    r->orig = g_strdup(name);
    r->pop = pop;
    g_object_set_data_full(G_OBJECT(pop), "cocon-ren", r, ren_free);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    GtkWidget *title = gtk_label_new(mk == MK_DIR ? _("Folder name") :
                                     mk == MK_FILE ? _("File name") : _("Rename"));
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "dim-label");
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    r->entry = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(r->entry), 28);
    gtk_entry_set_text(GTK_ENTRY(r->entry), name);
    GtkWidget *btn = gtk_button_new_with_mnemonic(mk ? _("C_reate") : _("_Rename"));
    gtk_style_context_add_class(gtk_widget_get_style_context(btn), "suggested-action");
    r->err = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(r->err), 0);
    gtk_label_set_line_wrap(GTK_LABEL(r->err), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(r->err), 36);
    gtk_box_pack_start(GTK_BOX(row), r->entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), r->err, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(pop), box);
    g_signal_connect_swapped(r->entry, "activate", G_CALLBACK(ren_commit), r);
    g_signal_connect_swapped(btn, "clicked", G_CALLBACK(ren_commit), r);
    g_signal_connect(pop, "closed", G_CALLBACK(pop_closed), NULL);
    gtk_widget_show_all(box);
    gtk_widget_hide(r->err);
    gtk_popover_popup(GTK_POPOVER(pop));
    gtk_widget_grab_focus(r->entry);
    ren_select(r);
    g_idle_add(ren_select_idle, g_object_ref(pop));
}

static void act_rename(Win *w) {
    GList *paths = sel_paths(w);
    if (g_list_length(paths) == 1 && !in_trash(w->dir)) {
        GtkTreeIter it;
        GFile *f;
        char *name;
        gboolean dir;
        gtk_tree_model_get_iter(w->filter, &it, paths->data);
        gtk_tree_model_get(w->filter, &it, COL_FILE, &f, COL_NAME, &name, COL_IS_DIR, &dir, -1);
        scroll_to(w, paths->data);
        rename_popover(w, paths->data, f, name, MK_NONE, dir);
        g_object_unref(f);
        g_free(name);
    }
    paths_free(paths);
}

/* Name popover for a new folder or empty file, first free name proposed. */
static void new_item(Win *w, int mk) {
    if (in_trash(w->dir))
        return;
    const char *base = mk == MK_DIR ? _("New Folder") : _("New File");
    char *name = g_strdup(base);
    GFile *f = g_file_get_child(w->dir, name);
    for (int i = 2; g_file_query_exists(f, NULL); i++) {
        g_object_unref(f);
        g_free(name);
        name = g_strdup_printf("%s %d", base, i);
        f = g_file_get_child(w->dir, name);
    }
    g_object_unref(f);
    sel_none(w);
    rename_popover(w, NULL, NULL, name, mk, mk == MK_DIR);
    g_free(name);
}

static void act_new_folder(Win *w) { new_item(w, MK_DIR); }
static void act_new_file(Win *w) { new_item(w, MK_FILE); }

/* ---------- new archive popover ---------- */

typedef struct {
    Win *w;
    GList *files;
    GtkWidget *pop, *entry, *combo, *err;
} Arc;

static void arc_free(gpointer data) {
    Arc *a = data;
    files_free(a->files);
    g_free(a);
}

static void arc_commit(Arc *a) {
    char *n = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(a->entry))));
    const char *ext = gtk_combo_box_get_active_id(GTK_COMBO_BOX(a->combo));
    const char *msg = NULL;
    if (!*n || !ext || strcmp(n, ".") == 0 || strcmp(n, "..") == 0)
        msg = _("Please enter a valid name.");
    else if (strchr(n, '/'))
        msg = _("Names cannot contain “/”.");
    if (msg) {
        gtk_label_set_text(GTK_LABEL(a->err), msg);
        gtk_widget_show(a->err);
    } else {
        char *full = g_strconcat(n, ext, NULL);
        GFile *dst = g_file_get_child(a->w->dir, full);
        if (g_file_query_exists(dst, NULL)) {
            char *m = g_strdup_printf(_("“%s” already exists."), full);
            gtk_label_set_text(GTK_LABEL(a->err), m);
            gtk_widget_show(a->err);
            g_free(m);
            g_free(full);
        } else {
            g_free(cfg.archive);
            cfg.archive = g_strdup(ext);
            g_free(a->w->select_after);
            a->w->select_after = full;
            op_start(a->w, OP_COMPRESS, a->files, dst);
            gtk_popover_popdown(GTK_POPOVER(a->pop));
        }
        g_object_unref(dst);
    }
    g_free(n);
}

/* Name and format of an archive of the selection, made in this folder. */
static void act_compress(Win *w) {
    GList *paths = sel_paths(w);
    if (!paths || in_trash(w->dir) || !g_file_is_native(w->dir)) {
        paths_free(paths);
        return;
    }
    GtkTreeIter it;
    char *name;
    gboolean dir;
    gtk_tree_model_get_iter(w->filter, &it, paths->data);
    gtk_tree_model_get(w->filter, &it, COL_NAME, &name, COL_IS_DIR, &dir, -1);
    if (paths->next) {
        g_free(name);
        name = g_strdup(_("Archive"));
    } else if (!dir) {
        char *dot = strrchr(name, '.');
        if (dot && dot != name)
            *dot = '\0';
    }
    scroll_to(w, paths->data);
    Arc *a = g_new0(Arc, 1);
    a->w = w;
    a->files = sel_files(w);
    a->pop = item_popover(w, paths->data);
    g_object_set_data_full(G_OBJECT(a->pop), "cocon-arc", a, arc_free);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    GtkWidget *title = gtk_label_new(_("Archive name"));
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "dim-label");
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->entry = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(a->entry), 24);
    gtk_entry_set_text(GTK_ENTRY(a->entry), name);
    a->combo = gtk_combo_box_text_new();
    for (guint i = 0; i < G_N_ELEMENTS(packers); i++)
        if (packer_ok(i))
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(a->combo), packers[i].ext,
                                      packers[i].ext);
    if (!cfg.archive || !gtk_combo_box_set_active_id(GTK_COMBO_BOX(a->combo), cfg.archive))
        gtk_combo_box_set_active(GTK_COMBO_BOX(a->combo), 0);
    GtkWidget *btn = gtk_button_new_with_mnemonic(_("C_reate"));
    gtk_style_context_add_class(gtk_widget_get_style_context(btn), "suggested-action");
    a->err = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(a->err), 0);
    gtk_label_set_line_wrap(GTK_LABEL(a->err), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(a->err), 36);
    gtk_box_pack_start(GTK_BOX(row), a->entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), a->combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), a->err, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(a->pop), box);
    g_signal_connect_swapped(a->entry, "activate", G_CALLBACK(arc_commit), a);
    g_signal_connect_swapped(btn, "clicked", G_CALLBACK(arc_commit), a);
    g_signal_connect(a->pop, "closed", G_CALLBACK(pop_closed), NULL);
    gtk_widget_show_all(box);
    gtk_widget_hide(a->err);
    gtk_popover_popup(GTK_POPOVER(a->pop));
    gtk_widget_grab_focus(a->entry);
    g_free(name);
    paths_free(paths);
}

/* ---------- properties ---------- */

typedef struct {
    int refs;
    GtkWidget *size_lbl;
    GCancellable *cancel;
    GList *files;
    goffset size;
    int count;
} Props;

static void props_unref(Props *p) {
    if (--p->refs)
        return;
    files_free(p->files);
    g_object_unref(p->cancel);
    g_free(p);
}

static void props_scan(Props *p, GFile *f) {
    GFileEnumerator *en = g_file_enumerate_children(f, "standard::name,standard::type,standard::size",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, p->cancel, NULL);
    GFileInfo *ci;
    while (en && (ci = g_file_enumerator_next_file(en, p->cancel, NULL))) {
        p->count++;
        p->size += g_file_info_get_size(ci);
        if (g_file_info_get_file_type(ci) == G_FILE_TYPE_DIRECTORY) {
            GFile *c = g_file_get_child(f, g_file_info_get_name(ci));
            props_scan(p, c);
            g_object_unref(c);
        }
        g_object_unref(ci);
    }
    if (en)
        g_object_unref(en);
}

static void props_thread(GTask *t, gpointer src, gpointer data, GCancellable *c) {
    (void)src;
    (void)c;
    Props *p = data;
    for (GList *l = p->files; l; l = l->next) {
        GFileInfo *i = g_file_query_info(l->data, "standard::type,standard::size",
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, p->cancel, NULL);
        if (!i)
            continue;
        p->size += g_file_info_get_size(i);
        if (g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY)
            props_scan(p, l->data);
        g_object_unref(i);
    }
    g_task_return_boolean(t, TRUE);
}

static void props_done(GObject *src, GAsyncResult *res, gpointer data) {
    (void)src;
    (void)res;
    Props *p = data;
    if (!g_cancellable_is_cancelled(p->cancel) && p->size_lbl) {
        char *sz = g_format_size_full(p->size, G_FORMAT_SIZE_LONG_FORMAT);
        char *t = p->count
            ? g_strdup_printf(ngettext("%s, %d item inside", "%s, %d items inside", p->count),
                              sz, p->count)
            : g_strdup(sz);
        gtk_label_set_text(GTK_LABEL(p->size_lbl), t);
        g_free(t);
        g_free(sz);
    }
    props_unref(p);
}

static void props_destroyed(GtkWidget *d, Props *p) {
    (void)d;
    g_cancellable_cancel(p->cancel);
    p->size_lbl = NULL;
    props_unref(p);
}

static void props_row(GtkWidget *grid, int row, const char *key, const char *val) {
    if (!val || !*val)
        return;
    GtkWidget *k = gtk_label_new(key), *v = gtk_label_new(val);
    gtk_label_set_xalign(GTK_LABEL(k), 1);
    gtk_label_set_yalign(GTK_LABEL(k), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(k), "dim-label");
    gtk_label_set_xalign(GTK_LABEL(v), 0);
    gtk_label_set_selectable(GTK_LABEL(v), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(v), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(v), PANGO_WRAP_WORD_CHAR);
    /* a wrapping label without a minimum width asks for one char per
     * line: the dialog then took the whole screen height */
    gtk_label_set_width_chars(GTK_LABEL(v), 28);
    gtk_label_set_max_width_chars(GTK_LABEL(v), 40);
    gtk_grid_attach(GTK_GRID(grid), k, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), v, 1, row, 1, 1);
}

static char *perm_string(guint32 mode) {
    char s[10];
    const char *c = "rwxrwxrwx";
    for (int i = 0; i < 9; i++)
        s[i] = mode & (1 << (8 - i)) ? c[i] : '-';
    s[9] = 0;
    return g_strdup(s);
}

/* Properties, one file of the user: "Executable" sets or clears x where
 * r is set (chmod +x / -x), applied at once. Owner, group and the other
 * bits stay for a terminal; root files go through Open as Root. */
static void on_exec_toggled(GtkToggleButton *b, gpointer u) {
    (void)u;
    const char *path = g_object_get_data(G_OBJECT(b), "path");
    const char *user = g_object_get_data(G_OBJECT(b), "user");
    GtkWidget *lbl = g_object_get_data(G_OBJECT(b), "perm-label");
    GStatBuf st;
    if (g_stat(path, &st) != 0) return;
    mode_t m = st.st_mode & 07777;
    m = gtk_toggle_button_get_active(b) ? m | ((m & 0444) >> 2) : m & ~0111;
    if (g_chmod(path, m) != 0) {
        error_dialog(GTK_WINDOW(gtk_widget_get_toplevel(GTK_WIDGET(b))),
                     _("Could not change the permissions"), g_strerror(errno));
        g_signal_handlers_block_by_func(b, on_exec_toggled, NULL);
        gtk_toggle_button_set_active(b, (st.st_mode & 0111) != 0);
        g_signal_handlers_unblock_by_func(b, on_exec_toggled, NULL);
        return;
    }
    char *ps = perm_string(m);
    char *txt = user ? g_strdup_printf("%s  (%s)", ps, user) : g_strdup(ps);
    if (GTK_IS_LABEL(lbl)) gtk_label_set_text(GTK_LABEL(lbl), txt);
    g_free(txt);
    g_free(ps);
}

static void exec_row(GtkWidget *grid, int row, GFile *f, guint32 mode, const char *user) {
    char *path = g_file_get_path(f);
    if (!path) return;
    GtkWidget *k = gtk_label_new(_("Executable"));
    gtk_label_set_xalign(GTK_LABEL(k), 1);
    gtk_style_context_add_class(gtk_widget_get_style_context(k), "dim-label");
    GtkWidget *x = gtk_check_button_new_with_label(_("Allow running it as a program"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(x), (mode & 0111) != 0);
    g_object_set_data_full(G_OBJECT(x), "path", path, g_free);
    g_object_set_data_full(G_OBJECT(x), "user", g_strdup(user), g_free);
    g_object_set_data(G_OBJECT(x), "perm-label", gtk_grid_get_child_at(GTK_GRID(grid), 1, row - 1));
    g_signal_connect(x, "toggled", G_CALLBACK(on_exec_toggled), NULL);
    gtk_grid_attach(GTK_GRID(grid), k, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), x, 1, row, 1, 1);
}

static void show_properties(Win *w, GList *files) {
    gboolean folder = FALSE;
    if (!files) {
        files = g_list_append(NULL, g_object_ref(w->dir));
        folder = TRUE;
    } else {
        files = g_list_copy_deep(files, (GCopyFunc)g_object_ref, NULL);
    }
    int n = g_list_length(files);
    GFileInfo *i = g_file_query_info(files->data,
        "standard::*,time::modified,unix::mode,unix::uid,owner::user,trash::orig-path",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
    GtkWidget *d = gtk_dialog_new_with_buttons(_("Properties"), GTK_WINDOW(w->window),
        GTK_DIALOG_DESTROY_WITH_PARENT | GTK_DIALOG_USE_HEADER_BAR, NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(d), 380, -1);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(top), 16);
    GdkPixbuf *pix = load_icon(n == 1 && i ? g_file_info_get_icon(i) : NULL, 64, FALSE);
    GtkWidget *img = gtk_image_new_from_pixbuf(pix);
    g_object_unref(pix);
    char *title = n == 1 ? display_name(files->data)
                         : g_strdup_printf(ngettext("%d item", "%d items", n), n);
    GtkWidget *tl = gtk_label_new(NULL);
    char *mk = g_markup_printf_escaped("<big><b>%s</b></big>", title);
    gtk_label_set_markup(GTK_LABEL(tl), mk);
    gtk_label_set_line_wrap(GTK_LABEL(tl), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(tl), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(tl), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(tl), 20);
    gtk_label_set_max_width_chars(GTK_LABEL(tl), 32);
    gtk_label_set_xalign(GTK_LABEL(tl), 0);
    g_free(mk);
    g_free(title);
    gtk_box_pack_start(GTK_BOX(top), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), tl, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(area), top, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 16);
    gtk_widget_set_margin_top(grid, 0);
    gtk_box_pack_start(GTK_BOX(area), grid, TRUE, TRUE, 0);

    Props *p = g_new0(Props, 1);
    p->refs = 2;
    p->files = files;
    p->cancel = g_cancellable_new();
    int row = 0;
    if (n == 1 && i) {
        gboolean dir = g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY;
        GFile *par = g_file_get_parent(files->data);
        char *loc = par ? g_file_get_parse_name(par) : NULL;
        char *date = fmt_date(g_file_info_get_attribute_uint64(i, G_FILE_ATTRIBUTE_TIME_MODIFIED));
        char *perm = NULL;
        if (g_file_info_has_attribute(i, G_FILE_ATTRIBUTE_UNIX_MODE)) {
            char *ps = perm_string(g_file_info_get_attribute_uint32(i, G_FILE_ATTRIBUTE_UNIX_MODE));
            const char *u = g_file_info_get_attribute_string(i, G_FILE_ATTRIBUTE_OWNER_USER);
            perm = u ? g_strdup_printf("%s  (%s)", ps, u) : g_strdup(ps);
            g_free(ps);
        }
        props_row(grid, row++, _("Type"), type_desc(g_file_info_get_content_type(i)));
        if (!dir) {
            char *sz = g_format_size_full(g_file_info_get_size(i), G_FORMAT_SIZE_LONG_FORMAT);
            props_row(grid, row++, _("Size"), sz);
            g_free(sz);
        } else {
            props_row(grid, row++, _("Size"), _("Computing…"));
        }
        if (g_file_info_get_is_symlink(i))
            props_row(grid, row++, _("Link to"), g_file_info_get_symlink_target(i));
        props_row(grid, row++, _("Location"), loc);
        props_row(grid, row++, _("Original location"),
            g_file_info_get_attribute_byte_string(i, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH));
        props_row(grid, row++, _("Modified"), date);
        props_row(grid, row++, _("Permissions"), perm);
        if (perm && !dir && !g_file_info_get_is_symlink(i) && !in_trash(files->data)
            && (as_root || g_file_info_get_attribute_uint32(i, G_FILE_ATTRIBUTE_UNIX_UID)
                           == getuid()))
            exec_row(grid, row++, files->data, g_file_info_get_attribute_uint32(i,
                     G_FILE_ATTRIBUTE_UNIX_MODE),
                     g_file_info_get_attribute_string(i, G_FILE_ATTRIBUTE_OWNER_USER));
        if (dir && !in_trash(files->data))
            p->size_lbl = gtk_grid_get_child_at(GTK_GRID(grid), 1, 1);
        g_free(loc);
        g_free(date);
        g_free(perm);
        if (par)
            g_object_unref(par);
    } else {
        props_row(grid, row++, _("Size"), _("Computing…"));
        p->size_lbl = gtk_grid_get_child_at(GTK_GRID(grid), 1, 0);
    }
    (void)folder;
    if (i)
        g_object_unref(i);
    g_signal_connect(d, "destroy", G_CALLBACK(props_destroyed), p);
    g_signal_connect(d, "response", G_CALLBACK(gtk_widget_destroy), NULL);
    gtk_widget_show_all(d);
    if (p->size_lbl) {
        GTask *t = g_task_new(NULL, NULL, props_done, p);
        g_task_set_task_data(t, p, NULL);
        g_task_run_in_thread(t, props_thread);
        g_object_unref(t);
    } else {
        props_unref(p);
    }
}

/* ---------- context menus ---------- */

static GtkWidget *mitem(GtkWidget *menu, const char *label, guint key,
                        GdkModifierType mods, GCallback cb, Win *w) {
    GtkWidget *it = gtk_menu_item_new_with_mnemonic(label);
    if (key)
        gtk_accel_label_set_accel(GTK_ACCEL_LABEL(gtk_bin_get_child(GTK_BIN(it))), key, mods);
    if (cb)
        g_signal_connect_swapped(it, "activate", cb, w);
    else
        gtk_widget_set_sensitive(it, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    return it;
}

static void msep(GtkWidget *menu) {
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
}

static void menu_deactivate(GtkWidget *menu) {
    g_idle_add(destroy_idle, menu);
}

static void menu_popup(Win *w, GtkWidget *menu, GdkEvent *ev) {
    gtk_menu_attach_to_widget(GTK_MENU(menu), w->window, NULL);
    g_signal_connect(menu, "deactivate", G_CALLBACK(menu_deactivate), NULL);
    gtk_widget_show_all(menu);
    if (ev && ev->type == GDK_BUTTON_PRESS)
        gtk_menu_popup_at_pointer(GTK_MENU(menu), ev);
    else
        gtk_menu_popup_at_widget(GTK_MENU(menu), cur_view(w), GDK_GRAVITY_CENTER,
                                 GDK_GRAVITY_NORTH_WEST, ev);
}

static void act_open(Win *w) { activate_selection(w, FALSE); }
static void act_open_new(Win *w) { activate_selection(w, TRUE); }
static void act_copy(Win *w) { clip_set(w, FALSE); }
static void act_cut(Win *w) { clip_set(w, TRUE); }
static void act_paste(Win *w) { paste_into(w, w->dir); }
static void act_terminal(Win *w) { open_terminal(w); }
static void act_select_all(Win *w) { sel_all(w); }
static void act_empty_trash(Win *w) { empty_trash(w); }
static void act_folder_props(Win *w) { show_properties(w, NULL); }

/* Optional tools (no hard dependency): their menu entries show up only
 * when they are installed. */
static gboolean have_prog(const char *name) {
    char *p = g_find_program_in_path(name);
    gboolean ok = p != NULL;
    g_free(p);
    return ok;
}

/* Desktop menu entry: it opens the cocon-shot options window, which hides
 * itself before the grab, so the menu never shows up in the shot. */
static gboolean have_shot(void) { return have_prog("cocon-shot"); }

/* Open as Root: a root window on the current folder (home for the trash),
 * through cocon-su (doas or the root password). Not offered when root. */
static gboolean can_root(void) { return !as_root && have_prog("cocon-su"); }

static void act_root(Win *w) {
    char *path = g_file_get_path(w->dir);
    if (!path)
        path = g_strdup(g_get_home_dir());
    char *argv[] = { "cocon-su", "cocon-files", path, NULL };
    GError *e = NULL;
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
        error_dialog(GTK_WINDOW(w->window), _("Could not open as root"), e->message);
        g_error_free(e);
    }
    g_free(path);
}

/* Desktop menu under Openbox: add or remove a desktop. The count goes
 * through EWMH (Openbox applies it at once) and into the user's Openbox
 * config, else a reconfigure (cocon-ctrl dark mode) or the next login
 * brings the old count back. */
#define MAX_DESKS 8

static gboolean is_openbox(void) {
    GdkScreen *s = gdk_screen_get_default();
    return GDK_IS_X11_SCREEN(s)
        && g_strcmp0(gdk_x11_screen_get_window_manager_name(s), "Openbox") == 0;
}

static int desks_count(void) {
    return gdk_x11_screen_get_number_of_desktops(gdk_screen_get_default());
}

/* The config Openbox loaded (_OB_CONFIG_FILE on the root window: rc.xml or
 * lxde-rc.xml), only when it lives in the user's home. */
static char *ob_config(void) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Atom type;
    int fmt;
    unsigned long n, after;
    unsigned char *data = NULL;
    char *p = NULL;
    if (XGetWindowProperty(dpy, DefaultRootWindow(dpy),
            XInternAtom(dpy, "_OB_CONFIG_FILE", False), 0, 1024, False,
            AnyPropertyType, &type, &fmt, &n, &after, &data) == Success
            && data && n && fmt == 8)
        p = g_strndup((char *)data, n);
    if (data)
        XFree(data);
    if (!p)
        p = g_build_filename(g_get_user_config_dir(), "openbox", "rc.xml", NULL);
    if (!g_str_has_prefix(p, g_get_home_dir())) {
        g_free(p);
        p = NULL;
    }
    return p;
}

/* <desktops><number>N</number>: one plain substitution, no XML parser */
static void desks_save(int n) {
    char *p = ob_config(), *s = NULL;
    if (p && g_file_get_contents(p, &s, NULL, NULL)) {
        char *d = strstr(s, "<desktops>");
        char *e = d ? strstr(d, "</desktops>") : NULL;
        char *a = d ? strstr(d, "<number>") : NULL;
        char *b = a ? strstr(a, "</number>") : NULL;
        if (b && e && b < e) {
            *a = '\0';
            char *out = g_strdup_printf("%s<number>%d%s", s, n, b);
            g_file_set_contents(p, out, -1, NULL);
            g_free(out);
        }
    }
    g_free(s);
    g_free(p);
}

static void desks_set(int n) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    XEvent ev = { 0 };
    ev.xclient.type = ClientMessage;
    ev.xclient.window = DefaultRootWindow(dpy);
    ev.xclient.message_type = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = n;
    XSendEvent(dpy, ev.xclient.window, False,
               SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    XFlush(dpy);
    desks_save(n);
}

static void act_desk_add(Win *w) { (void)w; desks_set(desks_count() + 1); }
static void act_desk_remove(Win *w) { (void)w; desks_set(desks_count() - 1); }

static void act_screenshot(Win *w) {
    char *argv[] = { "cocon-shot", NULL };
    GError *e = NULL;
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
        error_dialog(GTK_WINDOW(w->window), _("Could not take a screenshot"), e->message);
        g_error_free(e);
    }
}

static void act_paste_into(Win *w) {
    GList *f = sel_files(w);
    if (f)
        paste_into(w, f->data);
    files_free(f);
}

static void act_extract(Win *w) {
    GList *f = sel_files(w);
    op_start(w, OP_EXTRACT, f, NULL);
    files_free(f);
}

static void act_trash(Win *w) {
    GList *f = sel_files(w);
    delete_files(w, f, FALSE);
    files_free(f);
}

static void act_delete(Win *w) {
    GList *f = sel_files(w);
    delete_files(w, f, TRUE);
    files_free(f);
}

static void act_restore(Win *w) {
    GList *f = sel_files(w);
    restore_files(w, f);
    files_free(f);
}

static void act_props(Win *w) {
    GList *f = sel_files(w);
    if (f)
        show_properties(w, f);
    files_free(f);
}

static void act_open_with_other(Win *w) {
    GList *f = sel_files(w);
    if (f)
        app_chooser(w, f);
    files_free(f);
}

static void open_with_activate(GtkMenuItem *it, Win *w) {
    GList *f = sel_files(w);
    if (f)
        launch_app(w, g_object_get_data(G_OBJECT(it), "cocon-app"), f);
    files_free(f);
}

static void set_hidden(gboolean on);

static void hidden_toggled(GtkCheckMenuItem *it) {
    set_hidden(gtk_check_menu_item_get_active(it));
}

static void item_menu(Win *w, GdkEvent *ev) {
    GList *paths = sel_paths(w);
    int n = g_list_length(paths);
    gboolean all_dirs = TRUE, all_archives = TRUE;
    char *ct = NULL;
    for (GList *l = paths; l; l = l->next) {
        GtkTreeIter it;
        gboolean d;
        GFileInfo *info;
        GFile *f;
        gtk_tree_model_get_iter(w->filter, &it, l->data);
        gtk_tree_model_get(w->filter, &it, COL_IS_DIR, &d, COL_INFO, &info, COL_FILE, &f, -1);
        all_dirs &= d;
        all_archives &= !d && is_archive(f);
        g_object_unref(f);
        if (!ct && !d)
            ct = g_strdup(g_file_info_get_attribute_string(info,
                              G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE));
        g_object_unref(info);
    }
    paths_free(paths);
    GtkWidget *m = gtk_menu_new();
    if (in_trash(w->dir)) {
        mitem(m, _("_Restore"), 0, 0, G_CALLBACK(act_restore), w);
        msep(m);
        mitem(m, _("_Delete Permanently"), GDK_KEY_Delete, 0, G_CALLBACK(act_delete), w);
        msep(m);
        mitem(m, _("_Properties"), GDK_KEY_Return, GDK_MOD1_MASK, G_CALLBACK(act_props), w);
        menu_popup(w, m, ev);
        g_free(ct);
        return;
    }
    mitem(m, _("_Open"), GDK_KEY_Return, 0, G_CALLBACK(act_open), w);
    if (all_dirs) {
        mitem(m, _("Open in New _Window"), 0, 0, G_CALLBACK(act_open_new), w);
    } else {
        GtkWidget *ow = mitem(m, _("Open _With"), 0, 0, NULL, w), *sub = gtk_menu_new();
        GList *apps = ct ? g_app_info_get_recommended_for_type(ct) : NULL;
        if (!apps && ct)
            apps = g_app_info_get_all_for_type(ct);
        int k = 0;
        for (GList *l = apps; l && k < 12; l = l->next, k++) {
            GAppInfo *a = l->data;
            GtkWidget *it = gtk_menu_item_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            GIcon *gi = g_app_info_get_icon(a);
            gtk_box_pack_start(GTK_BOX(box), gi ? gtk_image_new_from_gicon(gi, GTK_ICON_SIZE_MENU)
                               : gtk_image_new(), FALSE, FALSE, 0);
            gtk_box_pack_start(GTK_BOX(box), gtk_label_new(g_app_info_get_name(a)), FALSE, FALSE, 0);
            gtk_container_add(GTK_CONTAINER(it), box);
            g_object_set_data_full(G_OBJECT(it), "cocon-app", g_object_ref(a), g_object_unref);
            g_signal_connect(it, "activate", G_CALLBACK(open_with_activate), w);
            gtk_menu_shell_append(GTK_MENU_SHELL(sub), it);
        }
        if (apps)
            msep(sub);
        g_list_free_full(apps, g_object_unref);
        mitem(sub, _("Other _Application…"), 0, 0, G_CALLBACK(act_open_with_other), w);
        gtk_widget_set_sensitive(ow, TRUE);
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(ow), sub);
    }
    if (all_archives)
        mitem(m, _("E_xtract Here"), 0, 0, G_CALLBACK(act_extract), w);
    if (g_file_is_native(w->dir))
        mitem(m, _("Compr_ess…"), 0, 0, G_CALLBACK(act_compress), w);
    msep(m);
    mitem(m, _("Cu_t"), GDK_KEY_x, GDK_CONTROL_MASK, G_CALLBACK(act_cut), w);
    mitem(m, _("_Copy"), GDK_KEY_c, GDK_CONTROL_MASK, G_CALLBACK(act_copy), w);
    if (n == 1 && all_dirs)
        mitem(m, _("_Paste Into Folder"), 0, 0, G_CALLBACK(act_paste_into), w);
    msep(m);
    if (n == 1)
        mitem(m, _("Rena_me…"), GDK_KEY_F2, 0, G_CALLBACK(act_rename), w);
    mitem(m, _("Move to T_rash"), GDK_KEY_Delete, 0, G_CALLBACK(act_trash), w);
    msep(m);
    mitem(m, _("_Properties"), GDK_KEY_Return, GDK_MOD1_MASK, G_CALLBACK(act_props), w);
    menu_popup(w, m, ev);
    g_free(ct);
}

static void bg_menu(Win *w, GdkEvent *ev) {
    GtkWidget *m = gtk_menu_new();
    if (w->desktop) {
        mitem(m, _("New _Folder…"), GDK_KEY_n, GDK_CONTROL_MASK | GDK_SHIFT_MASK,
              G_CALLBACK(act_new_folder), w);
        mitem(m, _("New _Empty File…"), 0, 0, G_CALLBACK(act_new_file), w);
        mitem(m, _("_Paste"), GDK_KEY_v, GDK_CONTROL_MASK, G_CALLBACK(act_paste), w);
        mitem(m, _("Select _All"), GDK_KEY_a, GDK_CONTROL_MASK, G_CALLBACK(act_select_all), w);
        msep(m);
        mitem(m, _("Open _Terminal Here"), GDK_KEY_F4, 0, G_CALLBACK(act_terminal), w);
        if (is_openbox()) {
            int n = desks_count();
            msep(m);
            if (n < MAX_DESKS)
                mitem(m, _("Add a _Desktop"), 0, 0, G_CALLBACK(act_desk_add), w);
            if (n > 1)
                mitem(m, _("_Remove a Desktop"), 0, 0, G_CALLBACK(act_desk_remove), w);
        }
        msep(m);
        mitem(m, _("Desktop _Background…"), 0, 0, G_CALLBACK(act_background), w);
        if (have_shot())
            mitem(m, _("Take a _Screenshot…"), 0, 0, G_CALLBACK(act_screenshot), w);
        menu_popup(w, m, ev);
        return;
    }
    if (in_trash(w->dir)) {
        mitem(m, _("_Empty Trash"), 0, 0, G_CALLBACK(act_empty_trash), w);
        menu_popup(w, m, ev);
        return;
    }
    mitem(m, _("New _Folder…"), GDK_KEY_n, GDK_CONTROL_MASK | GDK_SHIFT_MASK,
          G_CALLBACK(act_new_folder), w);
    mitem(m, _("New _Empty File…"), 0, 0, G_CALLBACK(act_new_file), w);
    mitem(m, _("_Paste"), GDK_KEY_v, GDK_CONTROL_MASK, G_CALLBACK(act_paste), w);
    msep(m);
    mitem(m, _("Select _All"), GDK_KEY_a, GDK_CONTROL_MASK, G_CALLBACK(act_select_all), w);
    GtkWidget *h = gtk_check_menu_item_new_with_mnemonic(_("Show _Hidden Files"));
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(h), cfg.show_hidden);
    gtk_accel_label_set_accel(GTK_ACCEL_LABEL(gtk_bin_get_child(GTK_BIN(h))),
                              GDK_KEY_h, GDK_CONTROL_MASK);
    g_signal_connect(h, "toggled", G_CALLBACK(hidden_toggled), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), h);
    msep(m);
    mitem(m, _("Open _Terminal Here"), GDK_KEY_F4, 0, G_CALLBACK(act_terminal), w);
    if (can_root())
        mitem(m, _("Open as _Root"), 0, 0, G_CALLBACK(act_root), w);
    mitem(m, _("_Properties"), 0, 0, G_CALLBACK(act_folder_props), w);
    menu_popup(w, m, ev);
}

/* ---------- global view settings ---------- */

static void action_state(Win *w, const char *name, GVariant *v) {
    GAction *a = g_action_map_lookup_action(G_ACTION_MAP(w->window), name);
    if (a)
        g_simple_action_set_state(G_SIMPLE_ACTION(a), v);
    else
        g_variant_unref(g_variant_ref_sink(v));
}

static void set_hidden(gboolean on) {
    cfg.show_hidden = on;
    for (GList *l = wins; l; l = l->next) {
        Win *w = l->data;
        action_state(w, "hidden", g_variant_new_boolean(on));
        if (w->filter)
            gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(w->filter));
        status_later(w);
    }
}

static void set_menubar(gboolean on) {
    cfg.show_menubar = on;
    for (GList *l = wins; l; l = l->next) {
        Win *w = l->data;
        if (w->desktop)
            continue;
        action_state(w, "menubar", g_variant_new_boolean(on));
        gtk_widget_set_visible(w->menubar, on);
    }
}

static void set_sort(int sort, gboolean desc) {
    cfg.sort = sort;
    cfg.sort_desc = desc;
    for (GList *l = wins; l; l = l->next) {
        Win *w = l->data;
        action_state(w, "sort", g_variant_new_string(sort_names[sort]));
        action_state(w, "reverse", g_variant_new_boolean(desc));
        apply_sort(w);
    }
}

/* Fixed cell sizes: GtkIconView then skips measuring every name with
 * Pango (5000 items: layout 1.1 s -> a few ms). One ellipsized line. */
static void apply_zoom(Win *w) {
    if (w->desktop)
        return;
    int s = cfg.icon_size, iw = MAX(s + 48, 88), lh, ypad;
    PangoLayout *l = gtk_widget_create_pango_layout(w->icon_view, "Ag");
    pango_layout_get_pixel_size(l, NULL, &lh);
    g_object_unref(l);
    gtk_cell_renderer_get_padding(w->icon_text, NULL, &ypad);
    gtk_cell_renderer_set_fixed_size(w->icon_pix, s, s);
    gtk_cell_renderer_set_fixed_size(w->icon_text, iw - 12, lh + 2 * ypad);
    g_object_set(w->icon_text, "wrap-width", iw - 12, NULL);
    gtk_icon_view_set_item_width(GTK_ICON_VIEW(w->icon_view), iw);
    refresh_icons(w);
}

static void zoom(int step) {
    int i = 0;
    while (i < N_ZOOM - 1 && zoom_levels[i] < cfg.icon_size)
        i++;
    i = step ? CLAMP(i + step, 0, N_ZOOM - 1) : 2;
    if (zoom_levels[i] == cfg.icon_size)
        return;
    cfg.icon_size = zoom_levels[i];
    for (GList *l = wins; l; l = l->next)
        apply_zoom(l->data);
}

static void set_view(Win *w, gboolean list) {
    if (list == w->list)
        return;
    GList *paths = sel_paths(w);
    w->list = cfg.list_view = list;
    gtk_stack_set_visible_child(GTK_STACK(w->stack), list ? w->list_sw : w->icon_sw);
    gtk_image_set_from_icon_name(GTK_IMAGE(w->view_img),
        list ? "view-grid-symbolic" : "view-list-symbolic", GTK_ICON_SIZE_BUTTON);
    sel_none(w);
    for (GList *l = paths; l; l = l->next)
        sel_path(w, l->data, TRUE);
    if (paths)
        scroll_to(w, paths->data);
    paths_free(paths);
    gtk_widget_grab_focus(cur_view(w));
}

static void icon_theme_changed(GtkIconTheme *th) {
    (void)th;
    g_hash_table_remove_all(icon_cache);
    for (GList *l = wins; l; l = l->next)
        refresh_icons(l->data);
}

/* ---------- view events (clicks and drag source) ---------- */

static GtkTreePath *path_at(Win *w, GtkWidget *v, double x, double y) {
    GtkTreePath *p = NULL;
    if (!w->filter)
        return NULL;
    if (w->desktop) {
        int i = desk_index_at(w, x, y);
        return i < 0 ? NULL : gtk_tree_path_new_from_indices(i, -1);
    }
    if (v == w->icon_view)
        p = gtk_icon_view_get_path_at_pos(GTK_ICON_VIEW(v), x, y);
    else
        gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(v), x, y, &p, NULL, NULL, NULL);
    return p;
}

static void pending_clear(Win *w) {
    if (w->pending)
        gtk_tree_path_free(w->pending);
    w->pending = NULL;
    w->pending_ctrl = FALSE;
}

/* Clicks on items are handled here, not by GTK: a press on an already
 * selected item keeps the selection (so a multi-selection can be
 * dragged), the select-only happens on release when no drag started. */
static gboolean view_press(GtkWidget *v, GdkEventButton *ev, Win *w) {
    if (v == w->tree_view && ev->window != gtk_tree_view_get_bin_window(GTK_TREE_VIEW(v)))
        return FALSE;
    gtk_widget_grab_focus(v);
    guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
    GtkTreePath *p = path_at(w, v, ev->x, ev->y);
    gboolean ret = FALSE;
    if (ev->type == GDK_2BUTTON_PRESS || ev->type == GDK_3BUTTON_PRESS) {
        if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1 && p
            && !(mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))) {
            pending_clear(w);
            w->drag_armed = FALSE;
            activate_selection(w, FALSE);
        }
        ret = p != NULL;
        goto out;
    }
    w->drag_armed = FALSE;
    pending_clear(w);
    switch (ev->button) {
    case 1:
        if (!p && w->desktop) {
            sel_none(w);
            w->dk_rubber = TRUE;
            w->rx0 = w->rx1 = ev->x;
            w->ry0 = w->ry1 = ev->y;
            ret = TRUE;
        }
        if (!p)
            break;
        w->drag_armed = TRUE;
        w->drag_x = ev->x;
        w->drag_y = ev->y;
        if (mods & GDK_SHIFT_MASK) {
            int a = w->anchor;
            if (a < 0) {
                GList *s = sel_paths(w);
                a = s ? gtk_tree_path_get_indices(s->data)[0] : -1;
                paths_free(s);
            }
            select_range(w, a, gtk_tree_path_get_indices(p)[0]);
        } else if (mods & GDK_CONTROL_MASK) {
            if (path_selected(w, p)) {
                w->pending = gtk_tree_path_copy(p);
                w->pending_ctrl = TRUE;
            } else {
                sel_path(w, p, TRUE);
            }
            w->anchor = gtk_tree_path_get_indices(p)[0];
        } else if (path_selected(w, p)) {
            w->pending = gtk_tree_path_copy(p);
        } else {
            select_only(w, p);
        }
        ret = TRUE;
        break;
    case 2:
        if (p) {
            GtkTreeIter it;
            GFile *f;
            gboolean dir;
            gtk_tree_model_get_iter(w->filter, &it, p);
            gtk_tree_model_get(w->filter, &it, COL_FILE, &f, COL_IS_DIR, &dir, -1);
            if (dir)
                win_new(f);
            g_object_unref(f);
        }
        ret = TRUE;
        break;
    case 3:
        if (p) {
            if (!path_selected(w, p))
                select_only(w, p);
            item_menu(w, (GdkEvent *)ev);
        } else {
            sel_none(w);
            bg_menu(w, (GdkEvent *)ev);
        }
        ret = TRUE;
        break;
    case 8:
        go_back(w);
        ret = TRUE;
        break;
    case 9:
        go_forward(w);
        ret = TRUE;
        break;
    }
out:
    if (p)
        gtk_tree_path_free(p);
    return ret;
}

static gboolean view_release(GtkWidget *v, GdkEventButton *ev, Win *w) {
    if (w->dk_rubber) {
        w->dk_rubber = FALSE;
        gtk_widget_queue_draw(v);
    }
    if (ev->button == 1 && w->pending) {
        if (w->pending_ctrl)
            sel_path(w, w->pending, FALSE);
        else
            select_only(w, w->pending);
    }
    pending_clear(w);
    w->drag_armed = FALSE;
    return FALSE;
}

static void desk_rubber(Win *w);
static void desk_hover(Win *w, int i);

static gboolean view_motion(GtkWidget *v, GdkEventMotion *ev, Win *w) {
    if (w->desktop && w->dk_rubber) {
        w->rx1 = ev->x;
        w->ry1 = ev->y;
        desk_rubber(w);
        return TRUE;
    }
    if (w->desktop && !(ev->state & GDK_BUTTON1_MASK))
        desk_hover(w, desk_index_at(w, ev->x, ev->y));
    if (!w->drag_armed || !(ev->state & GDK_BUTTON1_MASK))
        return FALSE;
    if (!gtk_drag_check_threshold(v, w->drag_x, w->drag_y, ev->x, ev->y))
        return TRUE;
    w->drag_armed = FALSE;
    pending_clear(w);
    gtk_drag_begin_with_coordinates(v, drag_targets,
        GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK, 1, (GdkEvent *)ev, -1, -1);
    return TRUE;
}

static gboolean view_scroll(GtkWidget *v, GdkEventScroll *ev, Win *w) {
    (void)v;
    if (!(ev->state & GDK_CONTROL_MASK) || w->list)
        return FALSE;
    double dx, dy;
    if (ev->direction == GDK_SCROLL_UP)
        zoom(1);
    else if (ev->direction == GDK_SCROLL_DOWN)
        zoom(-1);
    else if (gdk_event_get_scroll_deltas((GdkEvent *)ev, &dx, &dy) && dy != 0)
        zoom(dy < 0 ? 1 : -1);
    return TRUE;
}

static void item_activated(GtkIconView *iv, GtkTreePath *p, Win *w) {
    (void)iv;
    (void)p;
    activate_selection(w, FALSE);
}

static void row_activated(GtkTreeView *tv, GtkTreePath *p, GtkTreeViewColumn *c, Win *w) {
    (void)tv;
    (void)p;
    (void)c;
    activate_selection(w, FALSE);
}

static void selection_changed(GObject *o, Win *w) {
    (void)o;
    status_later(w);
}

static gboolean iv_tooltip(GtkWidget *v, int x, int y, gboolean kb, GtkTooltip *tip, Win *w) {
    GtkTreeModel *m;
    GtkTreePath *p;
    GtkTreeIter it;
    (void)w;
    if (!gtk_icon_view_get_tooltip_context(GTK_ICON_VIEW(v), &x, &y, kb, &m, &p, &it))
        return FALSE;
    char *name;
    gtk_tree_model_get(m, &it, COL_NAME, &name, -1);
    PangoLayout *l = gtk_widget_create_pango_layout(v, name);
    int pw;
    pango_layout_get_pixel_size(l, &pw, NULL);
    g_object_unref(l);
    gboolean show = pw > gtk_icon_view_get_item_width(GTK_ICON_VIEW(v)) - 12;
    if (show) {
        gtk_tooltip_set_text(tip, name);
        gtk_icon_view_set_tooltip_item(GTK_ICON_VIEW(v), tip, p);
    }
    gtk_tree_path_free(p);
    g_free(name);
    return show;
}

static void drag_begin(GtkWidget *v, GdkDragContext *ctx, Win *w) {
    (void)v;
    GList *paths = sel_paths(w);
    int n = g_list_length(paths);
    if (!n)
        return;
    GtkTreeIter it;
    GdkPixbuf *icon;
    gtk_tree_model_get_iter(w->filter, &it, paths->data);
    gtk_tree_model_get(w->filter, &it, COL_ICON, &icon, -1);
    paths_free(paths);
    GdkPixbuf *pix = fit(icon, 64);
    g_object_unref(icon);
    int pw = gdk_pixbuf_get_width(pix), ph = gdk_pixbuf_get_height(pix);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw + 14, ph + 14);
    cairo_t *cr = cairo_create(s);
    gdk_cairo_set_source_pixbuf(cr, pix, 0, 14);
    cairo_paint_with_alpha(cr, 0.85);
    if (n > 1) {
        char num[16];
        g_snprintf(num, sizeof num, "%d", n);
        cairo_arc(cr, pw + 2, 12, 11, 0, 2 * G_PI);
        cairo_set_source_rgb(cr, 0xf0 / 255.0, 0x96 / 255.0, 0x09 / 255.0);
        cairo_fill(cr);
        cairo_text_extents_t te;
        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11);
        cairo_text_extents(cr, num, &te);
        cairo_move_to(cr, pw + 2 - te.width / 2 - te.x_bearing, 12 - te.height / 2 - te.y_bearing);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_show_text(cr, num);
    }
    cairo_destroy(cr);
    cairo_surface_set_device_offset(s, -pw / 2, -(ph / 2 + 14));
    gtk_drag_set_icon_surface(ctx, s);
    cairo_surface_destroy(s);
    g_object_unref(pix);
}

static void drag_data_get(GtkWidget *v, GdkDragContext *ctx, GtkSelectionData *sd,
                          guint info, guint time, Win *w) {
    (void)v;
    (void)ctx;
    (void)time;
    GList *files = sel_files(w);
    int n = g_list_length(files), i = 0;
    if (info == 1) {
        GString *s = g_string_new(NULL);
        for (GList *l = files; l; l = l->next) {
            char *p = g_file_get_parse_name(l->data);
            g_string_append_printf(s, "%s%s", s->len ? "\n" : "", p);
            g_free(p);
        }
        gtk_selection_data_set_text(sd, s->str, -1);
        g_string_free(s, TRUE);
    } else {
        char **uris = g_new0(char *, n + 1);
        for (GList *l = files; l; l = l->next)
            uris[i++] = g_file_get_uri(l->data);
        gtk_selection_data_set_uris(sd, uris);
        g_strfreev(uris);
    }
    files_free(files);
}

/* ---------- drop targets (views, path bar buttons, sidebar) ---------- */

static void dnd_reset(Win *w) {
    g_clear_object(&w->dnd_ctx);
    files_free(w->dnd_files);
    w->dnd_files = NULL;
    g_clear_pointer(&w->dnd_src_fs, g_free);
    w->dnd_waiting = w->dnd_dropped = FALSE;
}

static void dnd_scroll_stop(Win *w) {
    if (w->scroll_timer)
        g_source_remove(w->scroll_timer);
    w->scroll_timer = 0;
    w->scroll_dir = 0;
}

static gboolean dnd_scroll_tick(gpointer data) {
    Win *w = data;
    GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(cur_view(w)));
    gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + w->scroll_dir * 24);
    return G_SOURCE_CONTINUE;
}

static void dnd_autoscroll(Win *w, GtkWidget *wid, int y) {
    int dir = 0;
    if (wid == w->icon_view || wid == w->tree_view) {
        int h = gtk_widget_get_allocated_height(wid);
        dir = y < 36 ? -1 : y > h - 36 ? 1 : 0;
    }
    w->scroll_dir = dir;
    if (dir && !w->scroll_timer)
        w->scroll_timer = g_timeout_add(60, dnd_scroll_tick, w);
    else if (!dir)
        dnd_scroll_stop(w);
}

static void dnd_highlight(Win *w, GtkWidget *wid, GtkTreePath *p, gboolean on) {
    if (w->desktop && wid == w->desk) {
        int i = on && p ? gtk_tree_path_get_indices(p)[0] : -1;
        if (i != w->dk_drop) {
            w->dk_drop = i;
            gtk_widget_queue_draw(wid);
        }
    } else if (wid == w->icon_view)
        gtk_icon_view_set_drag_dest_item(GTK_ICON_VIEW(wid), on ? p : NULL,
                                         GTK_ICON_VIEW_DROP_INTO);
    else if (wid == w->tree_view)
        gtk_tree_view_set_drag_dest_row(GTK_TREE_VIEW(wid), on ? p : NULL,
                                        GTK_TREE_VIEW_DROP_INTO_OR_AFTER);
    else if (on)
        gtk_drag_highlight(wid);
    else
        gtk_drag_unhighlight(wid);
}

/* Folder under the pointer, else the current folder. */
static GFile *dnd_target(Win *w, GtkWidget *wid, int x, int y, GtkTreePath **hl) {
    GFile *f = g_object_get_data(G_OBJECT(wid), "cocon-file");
    *hl = NULL;
    if (f)
        return g_object_ref(f);
    GtkTreePath *p = NULL;
    if (w->filter && wid == w->icon_view) {
        GtkIconViewDropPosition pos;
        gtk_icon_view_get_dest_item_at_pos(GTK_ICON_VIEW(wid), x, y, &p, &pos);
    } else if (w->filter && w->desktop) {
        p = path_at(w, wid, x, y);
    } else if (w->filter) {
        GtkTreeViewDropPosition pos;
        gtk_tree_view_get_dest_row_at_pos(GTK_TREE_VIEW(wid), x, y, &p, &pos);
    }
    if (p) {
        GtkTreeIter it;
        gboolean dir = FALSE;
        if (gtk_tree_model_get_iter(w->filter, &it, p)) {
            gtk_tree_model_get(w->filter, &it, COL_IS_DIR, &dir, COL_FILE, &f, -1);
            if (dir) {
                *hl = p;
                return f;
            }
            g_object_unref(f);
        }
        gtk_tree_path_free(p);
    }
    return w->dir ? g_object_ref(w->dir) : NULL;
}

/* Same filesystem = move, else copy; modifiers force the action;
 * dropping into the source folder (or into itself) does nothing. */
static GdkDragAction drop_action(Win *w, GdkDragContext *ctx, GList *files, GFile *target) {
    if (!files || !target)
        return 0;
    gboolean same_dir = TRUE;
    for (GList *l = files; l; l = l->next) {
        GFile *f = l->data, *p = g_file_get_parent(f);
        if (g_file_equal(f, target) || g_file_has_prefix(target, f)) {
            if (p)
                g_object_unref(p);
            return 0;
        }
        if (!p || !g_file_equal(p, target))
            same_dir = FALSE;
        if (p)
            g_object_unref(p);
    }
    GdkDragAction acts = gdk_drag_context_get_actions(ctx);
    if (in_trash(target))
        return (acts & GDK_ACTION_MOVE) && !same_dir ? GDK_ACTION_MOVE : 0;
    if (in_trash(w->dir) && !(acts & GDK_ACTION_MOVE))
        return 0;
    if (acts == GDK_ACTION_COPY || acts == GDK_ACTION_LINK)
        return acts;
    if (acts == GDK_ACTION_MOVE)
        return same_dir ? 0 : GDK_ACTION_MOVE;
    if (same_dir)
        return 0;
    if (!(acts & GDK_ACTION_MOVE))
        return acts & GDK_ACTION_COPY;
    if (!w->dnd_src_fs && files == w->dnd_files)
        w->dnd_src_fs = fs_id(files->data);
    const char *src_fs = files == w->dnd_files ? w->dnd_src_fs : NULL;
    char *own = NULL;
    if (!src_fs)
        src_fs = own = fs_id(files->data);
    if (!w->fs_file || !g_file_equal(w->fs_file, target)) {
        g_clear_object(&w->fs_file);
        g_free(w->fs_id);
        w->fs_file = g_object_ref(target);
        w->fs_id = fs_id(target);
    }
    gboolean same_fs = src_fs && w->fs_id && strcmp(src_fs, w->fs_id) == 0;
    g_free(own);
    return same_fs ? GDK_ACTION_MOVE : GDK_ACTION_COPY;
}

static OpKind action_kind(GdkDragAction a) {
    return a == GDK_ACTION_MOVE ? OP_MOVE : a == GDK_ACTION_LINK ? OP_LINK : OP_COPY;
}

static void dnd_update(Win *w, GdkDragContext *ctx) {
    GtkTreePath *hl;
    GFile *t = dnd_target(w, w->dnd_widget, w->dnd_x, w->dnd_y, &hl);
    GdkDragAction a = drop_action(w, ctx, w->dnd_files, t);
    dnd_highlight(w, w->dnd_widget, hl, a != 0);
    gdk_drag_status(ctx, a, w->dnd_time);
    if (hl)
        gtk_tree_path_free(hl);
    if (t)
        g_object_unref(t);
}

static void dnd_perform(Win *w, GdkDragContext *ctx) {
    GtkTreePath *hl;
    GFile *t = dnd_target(w, w->dnd_widget, w->dnd_x, w->dnd_y, &hl);
    GdkDragAction a = drop_action(w, ctx, w->dnd_files, t);
    dnd_highlight(w, w->dnd_widget, NULL, FALSE);
    dnd_scroll_stop(w);
    if (dbg())
        g_printerr("cocon-files: drop %d file(s), action %d\n", g_list_length(w->dnd_files), a);
    if (a)
        op_start(w, action_kind(a), w->dnd_files, t);
    gtk_drag_finish(ctx, a != 0, FALSE, w->dnd_time);
    dnd_reset(w);
    if (hl)
        gtk_tree_path_free(hl);
    if (t)
        g_object_unref(t);
}

static gboolean dnd_request(Win *w, GtkWidget *wid, GdkDragContext *ctx) {
    GdkAtom target = gtk_drag_dest_find_target(wid, ctx, NULL);
    if (target == GDK_NONE)
        return FALSE;
    dnd_reset(w);
    w->dnd_ctx = g_object_ref(ctx);
    w->dnd_waiting = TRUE;
    gtk_drag_get_data(wid, ctx, target, w->dnd_time);
    return TRUE;
}

static gboolean on_drag_motion(GtkWidget *wid, GdkDragContext *ctx, int x, int y,
                               guint time, Win *w) {
    w->dnd_widget = wid;
    w->dnd_x = x;
    w->dnd_y = y;
    w->dnd_time = time;
    if (ctx != w->dnd_ctx && !dnd_request(w, wid, ctx)) {
        gdk_drag_status(ctx, 0, time);
        return TRUE;
    }
    dnd_autoscroll(w, wid, y);
    if (w->dnd_waiting)
        gdk_drag_status(ctx, 0, time);
    else
        dnd_update(w, ctx);
    return TRUE;
}

static void on_drag_leave(GtkWidget *wid, GdkDragContext *ctx, guint time, Win *w) {
    (void)ctx;
    (void)time;
    dnd_highlight(w, wid, NULL, FALSE);
    dnd_scroll_stop(w);
}

static gboolean on_drag_drop(GtkWidget *wid, GdkDragContext *ctx, int x, int y,
                             guint time, Win *w) {
    w->dnd_widget = wid;
    w->dnd_x = x;
    w->dnd_y = y;
    w->dnd_time = time;
    if (ctx == w->dnd_ctx && !w->dnd_waiting) {
        dnd_perform(w, ctx);
        return TRUE;
    }
    if (ctx != w->dnd_ctx && !dnd_request(w, wid, ctx)) {
        gtk_drag_finish(ctx, FALSE, FALSE, time);
        return TRUE;
    }
    w->dnd_dropped = TRUE;
    return TRUE;
}

static void on_drag_data_received(GtkWidget *wid, GdkDragContext *ctx, int x, int y,
                                  GtkSelectionData *sd, guint info, guint time, Win *w) {
    (void)x;
    (void)y;
    (void)info;
    (void)time;
    /* the views' own handlers expect model DnD: never let them run */
    g_signal_stop_emission_by_name(wid, "drag-data-received");
    if (ctx != w->dnd_ctx || !w->dnd_waiting)
        return;
    w->dnd_waiting = FALSE;
    char **uris = gtk_selection_data_get_uris(sd);
    for (int i = 0; uris && uris[i]; i++)
        w->dnd_files = g_list_prepend(w->dnd_files, g_file_new_for_uri(uris[i]));
    w->dnd_files = g_list_reverse(w->dnd_files);
    g_strfreev(uris);
    if (w->dnd_dropped)
        dnd_perform(w, ctx);
    else
        dnd_update(w, ctx);
}

static void drop_setup(Win *w, GtkWidget *wid) {
    gtk_drag_dest_set(wid, 0, drop_targets, G_N_ELEMENTS(drop_targets),
                      GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK);
    g_signal_connect(wid, "drag-motion", G_CALLBACK(on_drag_motion), w);
    g_signal_connect(wid, "drag-leave", G_CALLBACK(on_drag_leave), w);
    g_signal_connect(wid, "drag-drop", G_CALLBACK(on_drag_drop), w);
    g_signal_connect(wid, "drag-data-received", G_CALLBACK(on_drag_data_received), w);
}

static int sb_drag_action(GtkPlacesSidebar *sb, GdkDragContext *ctx, GFile *dest,
                          GList *files, Win *w) {
    (void)sb;
    return drop_action(w, ctx, files, dest);
}

static void sb_drag_drop(GtkPlacesSidebar *sb, GFile *dest, GList *files, int action, Win *w) {
    (void)sb;
    if (action)
        op_start(w, action_kind(action), files, dest);
}

static void sb_open(GtkPlacesSidebar *sb, GFile *loc, GtkPlacesOpenFlags flags, Win *w) {
    (void)sb;
    if (flags & (GTK_PLACES_OPEN_NEW_WINDOW | GTK_PLACES_OPEN_NEW_TAB))
        win_new(loc);
    else
        win_open(w, loc, TRUE);
}

static void sb_error(GtkPlacesSidebar *sb, const char *msg, const char *detail, Win *w) {
    (void)sb;
    error_dialog(GTK_WINDOW(w->window), msg, detail);
}

static GtkWidget *sidebar_new(Win *w) {
    GtkWidget *wid = gtk_places_sidebar_new();
    GtkPlacesSidebar *sb = GTK_PLACES_SIDEBAR(wid);
    /* local-only would hide the trash (trash:/// is not a native path) */
    gtk_places_sidebar_set_local_only(sb, FALSE);
    gtk_places_sidebar_set_show_other_locations(sb, FALSE);
    gtk_places_sidebar_set_show_recent(sb, FALSE);
    gtk_places_sidebar_set_show_enter_location(sb, FALSE);
    gtk_places_sidebar_set_show_desktop(sb, TRUE);
    gtk_places_sidebar_set_show_trash(sb, TRUE);
    gtk_places_sidebar_set_open_flags(sb, GTK_PLACES_OPEN_NORMAL | GTK_PLACES_OPEN_NEW_WINDOW);
    g_signal_connect(sb, "open-location", G_CALLBACK(sb_open), w);
    g_signal_connect(sb, "show-error-message", G_CALLBACK(sb_error), w);
    g_signal_connect(sb, "drag-action-requested", G_CALLBACK(sb_drag_action), w);
    g_signal_connect(sb, "drag-perform-drop", G_CALLBACK(sb_drag_drop), w);
    return wid;
}

/* ---------- USB drives and internal disks without gvfs ----------
 *
 * GtkPlacesSidebar shows the drives of the GIO volume monitor: without
 * gvfs-udisks2, only what is already mounted. So the USB partitions get
 * their own section under the places (sysfs, labels from
 * /dev/disk/by-label), mounted or not, each keeping its place: a click
 * mounts through cocon-ctrl-helper (cocon-su: doas, no password for
 * admins) in /media/USER/LABEL and opens it, the eject button unmounts
 * through it. The partitions of the internal disks follow (another
 * system, a data disk): they mount through cocon-disk-helper, the same
 * script outside the doas nopass rule, so the admin types a password
 * as with udisks. Not the EFI partition, a swap or what /etc/fstab
 * already mounts. GIO would list the mount a second time in the sidebar
 * (its own unmount runs a plain umount, refused to a user): that row is
 * filtered out. The drives go with Computer and the bookmarks come last:
 * a second GtkPlacesSidebar below the drives shows only the bookmarks
 * (so they keep reorder, rename and drop to add), the first one all but
 * them. With gvfs-udisks2 installed, one sidebar does it all and nothing
 * here runs. */

#define CTRL_HELPER     "/usr/libexec/cocon-ctrl-helper"
#define DISK_HELPER     "/usr/libexec/cocon-disk-helper"
#define GVFS_UDISKS     "/usr/share/gvfs/remote-volume-monitors/udisks2.monitor"

static gboolean usb_on;
static guint usb_timer;

typedef struct { char *dev, *name, *tip, *dir; const char *icon; gboolean internal; } Usb;

static void usb_free(Usb *u) {
    g_free(u->dev);
    g_free(u->name);
    g_free(u->tip);
    g_free(u->dir);
    g_free(u);
}

/* USB first, then the internal disks, by device name */
static int usb_cmp(const Usb *a, const Usb *b) {
    if (a->internal != b->internal)
        return a->internal - b->internal;
    return strcmp(a->dev, b->dev);
}

static char *sys_read(const char *dir, const char *file) {
    char *p = g_build_filename(dir, file, NULL), *c = NULL;
    g_file_get_contents(p, &c, NULL, NULL);
    g_free(p);
    return c ? g_strstrip(c) : NULL;
}

/* Block device on a USB host: sda, sda1 */
static gboolean is_usb(const char *dev) {
    char *p = g_build_filename("/sys/class/block", dev, NULL), *r = realpath(p, NULL);
    gboolean usb = r && strstr(r, "/usb");
    free(r);
    g_free(p);
    return usb;
}

/* udev property of a block device (ID_FS_TYPE...), readable by users */
static char *udev_prop(const char *dev, const char *key) {
    char *p = g_build_filename("/sys/class/block", dev, NULL);
    char *mm = sys_read(p, "dev"), *data = NULL, *v = NULL;
    g_free(p);
    if (!mm)
        return NULL;
    p = g_strdup_printf("/run/udev/data/b%s", mm);
    if (g_file_get_contents(p, &data, NULL, NULL)) {
        char *k = g_strdup_printf("E:%s=", key);
        char **lines = g_strsplit(data, "\n", -1);
        for (int i = 0; lines[i] && !v; i++)
            if (g_str_has_prefix(lines[i], k))
                v = g_strdup(lines[i] + strlen(k));
        g_strfreev(lines);
        g_free(k);
    }
    g_free(data);
    g_free(p);
    g_free(mm);
    return v;
}

/* Block names /etc/fstab names (/dev/x, UUID=, PARTUUID=, LABEL=) */
static GHashTable *fstab_devs(void) {
    GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    static const char *const tags[][2] = {
        { "UUID=", "/dev/disk/by-uuid/" }, { "PARTUUID=", "/dev/disk/by-partuuid/" },
        { "LABEL=", "/dev/disk/by-label/" } };
    char *c = NULL;
    if (!g_file_get_contents("/etc/fstab", &c, NULL, NULL))
        return h;
    char **lines = g_strsplit(c, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char spec[256], *path = NULL;
        if (sscanf(lines[i], "%255s", spec) != 1 || spec[0] == '#')
            continue;
        if (g_str_has_prefix(spec, "/dev/"))
            path = g_strdup(spec);
        for (guint t = 0; t < G_N_ELEMENTS(tags) && !path; t++)
            if (g_str_has_prefix(spec, tags[t][0]))
                path = g_strconcat(tags[t][1], spec + strlen(tags[t][0]), NULL);
        char *r = path ? realpath(path, NULL) : NULL;
        if (r)
            g_hash_table_add(h, g_path_get_basename(r));
        free(r);
        g_free(path);
    }
    g_strfreev(lines);
    g_free(c);
    return h;
}

/* Internal disks worth a look: no loop, ram, device mapper, RAID, optical */
static gboolean is_disk(const char *disk) {
    static const char *const no[] = { "loop", "ram", "zram", "dm-", "md", "sr", "fd", "nbd" };
    for (guint i = 0; i < G_N_ELEMENTS(no); i++)
        if (g_str_has_prefix(disk, no[i]))
            return FALSE;
    return TRUE;
}

/* An internal partition to offer: a file system the helper mounts, not
 * the EFI partition, not in fstab (that one has its own mount point) */
static gboolean internal_ok(const char *dev, GHashTable *fstab) {
    static const char *const fs[] = { "vfat", "exfat", "ntfs", "ext2", "ext3", "ext4",
        "btrfs", "xfs", "f2fs", "hfsplus" };
    char *type = udev_prop(dev, "ID_FS_TYPE"), *part = udev_prop(dev, "ID_PART_ENTRY_TYPE");
    gboolean ok = FALSE;
    for (guint i = 0; type && i < G_N_ELEMENTS(fs); i++)
        ok = ok || !strcmp(type, fs[i]);
    if (part && (!g_ascii_strcasecmp(part, "c12a7328-f81f-11d2-ba4b-00a0c93ec93b")
                 || !strcmp(part, "0xef")))
        ok = FALSE;
    if (g_hash_table_contains(fstab, dev))
        ok = FALSE;
    g_free(type);
    g_free(part);
    return ok;
}

/* Mounted block devices: block name (sda1) -> mount point */
static GHashTable *mounts_read(void) {
    GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char *c = NULL;
    if (!g_file_get_contents("/proc/mounts", &c, NULL, NULL))
        return h;
    char **lines = g_strsplit(c, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char **f = g_strsplit(lines[i], " ", 3);
        if (f[0] && f[1] && g_str_has_prefix(f[0], "/dev/")) {
            char *r = realpath(f[0], NULL);
            g_hash_table_insert(h, g_path_get_basename(r ? r : f[0]),
                                g_strcompress(f[1]));   /* \040 for a space */
            free(r);
        }
        g_strfreev(f);
    }
    g_strfreev(lines);
    g_free(c);
    return h;
}

/* /dev/disk/by-label: block name -> label (udev writes \x20 for a space) */
static GHashTable *dev_labels(void) {
    GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    GDir *d = g_dir_open("/dev/disk/by-label", 0, NULL);
    const char *n;
    while (d && (n = g_dir_read_name(d))) {
        char *p = g_build_filename("/dev/disk/by-label", n, NULL), *r = realpath(p, NULL);
        if (r) {
            GString *s = g_string_new(NULL);
            for (const char *q = n; *q; q++) {
                unsigned x;
                if (q[0] == '\\' && q[1] == 'x' && sscanf(q + 2, "%2x", &x) == 1) {
                    g_string_append_c(s, (char)x);
                    q += 3;
                } else {
                    g_string_append_c(s, *q);
                }
            }
            g_hash_table_replace(h, g_path_get_basename(r), g_utf8_make_valid(s->str, -1));
            g_string_free(s, TRUE);
            free(r);
        }
        g_free(p);
    }
    if (d)
        g_dir_close(d);
    return h;
}

/* Partitions of the USB and internal disks, the disk itself when it has
 * no partition table. Mounted ones carry their mount point (only in
 * /media: the helper unmounts nothing else, so others are left out). */
static GList *usb_scan(void) {
    GList *out = NULL;
    GHashTable *mnt = mounts_read(), *labels = dev_labels(), *fstab = fstab_devs();
    GDir *d = g_dir_open("/sys/block", 0, NULL);
    const char *disk;
    while (d && (disk = g_dir_read_name(d))) {
        gboolean internal = !is_usb(disk);
        if (internal && !is_disk(disk))
            continue;
        char *sys = g_build_filename("/sys/block", disk, NULL);
        char *model = sys_read(sys, "device/model");
        /* icons of gvfs-udisks2: a key (removable media), else a USB disk */
        char *rm = sys_read(sys, "removable");
        const char *icon = internal ? "drive-harddisk-symbolic"
            : rm && !strcmp(rm, "1") ? "media-removable-symbolic"
            : "drive-harddisk-usb-symbolic";
        g_free(rm);
        GPtrArray *parts = g_ptr_array_new_with_free_func(g_free);
        GDir *pd = g_dir_open(sys, 0, NULL);
        const char *p;
        while (pd && (p = g_dir_read_name(pd))) {
            char *f = g_build_filename(sys, p, "partition", NULL);
            if (g_str_has_prefix(p, disk) && g_file_test(f, G_FILE_TEST_EXISTS))
                g_ptr_array_add(parts, g_strdup(p));
            g_free(f);
        }
        if (pd)
            g_dir_close(pd);
        if (!parts->len)
            g_ptr_array_add(parts, g_strdup(disk));
        for (guint i = 0; i < parts->len; i++) {
            const char *dev = parts->pdata[i], *dir = g_hash_table_lookup(mnt, dev);
            char *ps = g_build_filename("/sys/class/block", dev, NULL), *sz = sys_read(ps, "size");
            guint64 bytes = sz ? g_ascii_strtoull(sz, NULL, 10) * 512 : 0;
            /* an extended partition is 1 KiB, an empty card reader 0 */
            if (bytes >= 1024 * 1024 && (!dir || g_str_has_prefix(dir, "/media/"))
                && (!internal || internal_ok(dev, fstab))) {
                Usb *u = g_new0(Usb, 1);
                u->internal = internal;
                u->icon = icon;
                char *size = g_format_size(bytes);
                const char *label = g_hash_table_lookup(labels, dev);
                u->dev = g_strdup(dev);
                u->dir = g_strdup(dir);
                /* TRANSLATORS: %s is a size, "16 GB Volume" */
                u->name = label && *label ? g_strdup(label) : g_strdup_printf(_("%s Volume"), size);
                u->tip = g_strdup_printf("%s\n/dev/%s, %s%s%s",
                    model && *model ? model : internal ? _("Internal disk") : _("USB drive"),
                    dev, size,
                    dir ? "\n" : "", dir ? dir : "");
                out = g_list_insert_sorted(out, u, (GCompareFunc)usb_cmp);
                g_free(size);
            }
            g_free(sz);
            g_free(ps);
        }
        g_ptr_array_free(parts, TRUE);
        g_free(model);
        g_free(sys);
    }
    if (d)
        g_dir_close(d);
    g_hash_table_destroy(mnt);
    g_hash_table_destroy(labels);
    g_hash_table_destroy(fstab);
    return out;
}

/* GTK 3.22 sidebar rows (private enum SectionType): computer 1,
 * mounts 2, cloud 3, bookmarks 4 */
#define SECTION_BOOKMARKS 4

static int sb_section(GtkListBoxRow *row) {
    int sec = 0;
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(row), "section-type"))
        g_object_get(row, "section-type", &sec, NULL);
    return sec;
}

/* A server bookmark, mounted, gets the plain folder icon from GTK: give
 * it the remote one, as when it is not mounted. */
static void sb_remote_icon(GtkListBoxRow *row) {
    char *uri = NULL;
    g_object_get(row, "uri", &uri, NULL);
    if (uri && !g_str_has_prefix(uri, "file:") && !g_str_has_prefix(uri, "trash:")) {
        GIcon *cur = NULL;
        if (g_object_class_find_property(G_OBJECT_GET_CLASS(row), "start-icon"))
            g_object_get(row, "start-icon", &cur, NULL);
        const char *const *names = G_IS_THEMED_ICON(cur)
            ? g_themed_icon_get_names(G_THEMED_ICON(cur)) : NULL;
        if (cur && !(names && !strcmp(names[0], "folder-remote-symbolic"))) {
            GIcon *i = g_themed_icon_new("folder-remote-symbolic");
            g_object_set(row, "start-icon", i, NULL);
            g_object_unref(i);
        }
        g_clear_object(&cur);
    }
    g_free(uri);
}

/* An fstab entry whose device is not there: the live fstab lists
 * /dev/cdrom, which /init links only when the machine has an optical
 * drive. GIO still shows it, a "cdrom" that cannot mount. */
static gboolean sb_phantom(GtkListBoxRow *row) {
    GObjectClass *k = G_OBJECT_GET_CLASS(row);
    GVolume *v = NULL;
    GDrive *dr = NULL;
    char *dev = NULL;
    if (g_object_class_find_property(k, "volume"))
        g_object_get(row, "volume", &v, NULL);
    if (g_object_class_find_property(k, "drive"))
        g_object_get(row, "drive", &dr, NULL);
    if (v)
        dev = g_volume_get_identifier(v, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE);
    else if (dr)
        dev = g_drive_get_identifier(dr, "unix-device");    /* KIND macro: GLib 2.58 */
    gboolean gone = dev && g_str_has_prefix(dev, "/dev/") && access(dev, F_OK) != 0;
    g_free(dev);
    g_clear_object(&v);
    g_clear_object(&dr);
    return gone;
}

/* Which rows a sidebar shows: all of them (one sidebar), all but the
 * bookmarks (the one above the USB drives), the bookmarks only. */
enum { SB_ALL, SB_NO_BM, SB_BM_ONLY };

/* Bookmarks sidebar: its section only. The other ones: no phantom
 * drive, and with the USB section, no bookmarks and not GIO's own row
 * for a USB mount in /media, ours stands for it. */
static gboolean sb_row_visible(GtkListBoxRow *row, gpointer d) {
    int mode = GPOINTER_TO_INT(d);
    if (!g_object_class_find_property(G_OBJECT_GET_CLASS(row), "uri"))
        return TRUE;
    if (mode == SB_BM_ONLY) {
        if (sb_section(row) != SECTION_BOOKMARKS)
            return FALSE;
        sb_remote_icon(row);
        return TRUE;
    }
    if (sb_phantom(row))
        return FALSE;
    if (mode == SB_ALL)
        return TRUE;
    if (sb_section(row) == SECTION_BOOKMARKS)
        return FALSE;
    char *uri = NULL, *path = NULL;
    g_object_get(row, "uri", &uri, NULL);
    gboolean show = TRUE;
    if (uri && g_str_has_prefix(uri, "file:///media/")
        && (path = g_filename_from_uri(uri, NULL, NULL))) {
        GHashTable *mnt = mounts_read(), *fstab = fstab_devs();
        GHashTableIter it;
        gpointer dev, dir;
        g_hash_table_iter_init(&it, mnt);
        while (show && g_hash_table_iter_next(&it, &dev, &dir))
            if (!strcmp(dir, path) && (is_usb(dev) || internal_ok(dev, fstab)))
                show = FALSE;
        g_hash_table_destroy(mnt);
        g_hash_table_destroy(fstab);
    }
    g_free(path);
    g_free(uri);
    return show;
}

static GtkWidget *find_list_box(GtkWidget *wid) {
    if (GTK_IS_LIST_BOX(wid))
        return wid;
    GtkWidget *found = NULL;
    if (GTK_IS_CONTAINER(wid)) {
        GList *ch = gtk_container_get_children(GTK_CONTAINER(wid));
        for (GList *l = ch; l && !found; l = l->next)
            found = find_list_box(l->data);
        g_list_free(ch);
    }
    return found;
}

/* Our row of the folder shown, or none */
static void usb_select(Win *w) {
    if (!w->usb_list)
        return;
    char *path = w->dir ? g_file_get_path(w->dir) : NULL;
    GtkListBoxRow *sel = NULL;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(w->usb_list));
    for (GList *l = rows; l && path; l = l->next) {
        GFile *f = g_object_get_data(l->data, "cocon-file");
        char *dir = f ? g_file_get_path(f) : NULL;
        size_t n = dir ? strlen(dir) : 0;
        if (dir && !strncmp(path, dir, n) && (path[n] == '/' || !path[n]))
            sel = l->data;
        g_free(dir);
    }
    g_list_free(rows);
    g_free(path);
    if (sel)
        gtk_list_box_select_row(GTK_LIST_BOX(w->usb_list), sel);
    else
        gtk_list_box_unselect_all(GTK_LIST_BOX(w->usb_list));
}

/* cocon-su (doas, or su with the root password), doas -n without it.
 * The helper reads the user from doas, the argument is for su. */
static GSubprocess *helper_run(const char *helper, const char *action, const char *dev,
                               GError **e) {
    const char *argv[] = { "cocon-su", helper, action, dev, g_get_user_name(), NULL, NULL };
    if (!have_prog("cocon-su")) {
        const char *doas[] = { "doas", "-n", helper, action, dev, g_get_user_name(), NULL };
        memcpy(argv, doas, sizeof doas);
    }
    return g_subprocess_newv(argv,
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE, e);
}

/* A drive pulled out without unmount: the helper drops its dead mount
 * and the empty folders left in /media/USER. doas -n, no dialog: it is
 * a nopass rule for admins, nothing happens for others. */
static void helper_clean(void) {
    if (!have_prog("doas"))
        return;
    const char *argv[] = { "doas", "-n", CTRL_HELPER, "clean", g_get_user_name(), NULL };
    GSubprocess *p = g_subprocess_newv(argv,
        G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
    if (p) {
        g_subprocess_wait_async(p, NULL, NULL, NULL);
        g_object_unref(p);
    }
}

typedef struct { guint win; char *dev; gboolean mount; } UsbOp;

static void usb_done(GObject *src, GAsyncResult *res, gpointer data) {
    UsbOp *op = data;
    char *err = NULL;
    GError *e = NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, NULL, &err, &e);
    Win *w = NULL;
    for (GList *l = wins; l; l = l->next)
        if (((Win *)l->data)->id == op->win)
            w = l->data;
    GHashTable *mnt = mounts_read();
    const char *dir = g_hash_table_lookup(mnt, op->dev);
    /* no change and nothing printed: the password dialog was cancelled */
    if (w && op->mount && dir) {
        GFile *f = g_file_new_for_path(dir);
        win_open(w, f, TRUE);
        g_object_unref(f);
    } else if (w && op->mount == (dir == NULL) && (e || (err && *g_strstrip(err)))) {
        error_dialog(GTK_WINDOW(w->window), op->mount ? _("Could not mount the drive")
                     : _("Could not unmount the drive"), e ? e->message : err);
    }
    g_hash_table_destroy(mnt);
    if (e)
        g_error_free(e);
    g_free(err);
    g_free(op->dev);
    g_free(op);
}

/* An internal disk mounts through the helper that asks a password; any
 * unmount (only in /media) goes through the one that does not. */
static void usb_op(Win *w, const char *dev, gboolean mount, gboolean internal) {
    GError *e = NULL;
    GSubprocess *p = helper_run(mount && internal ? DISK_HELPER : CTRL_HELPER,
                                mount ? "mount" : "umount", dev, &e);
    if (!p) {
        error_dialog(GTK_WINDOW(w->window), mount ? _("Could not mount the drive")
                     : _("Could not unmount the drive"), e->message);
        g_error_free(e);
        return;
    }
    UsbOp *op = g_new0(UsbOp, 1);
    op->win = w->id;
    op->dev = g_strdup(dev);
    op->mount = mount;
    g_subprocess_communicate_utf8_async(p, NULL, NULL, usb_done, op);
    g_object_unref(p);
}

static void usb_eject(GtkButton *b, Win *w) {
    usb_op(w, g_object_get_data(G_OBJECT(b), "dev"), FALSE, FALSE);
}

static void usb_activated(GtkListBox *lb, GtkListBoxRow *row, Win *w) {
    (void)lb;
    GFile *f = g_object_get_data(G_OBJECT(row), "cocon-file");
    if (f)
        win_open(w, f, TRUE);
    else
        usb_op(w, g_object_get_data(G_OBJECT(row), "dev"), TRUE,
               GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "internal")));
}

static void usb_fill(Win *w, GList *devs) {
    if (!w->usb_list)
        return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(w->usb_list));
    for (GList *l = rows; l; l = l->next)
        gtk_widget_destroy(l->data);
    g_list_free(rows);
    for (GList *l = devs; l; l = l->next) {
        Usb *u = l->data;
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        GtkWidget *label = gtk_label_new(u->name);
        gtk_box_pack_start(GTK_BOX(box), gtk_image_new_from_icon_name(u->icon,
            GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_box_pack_start(GTK_BOX(box), label, TRUE, TRUE, 0);
        g_object_set_data_full(G_OBJECT(row), "dev", g_strdup(u->dev), g_free);
        g_object_set_data(G_OBJECT(row), "internal", GINT_TO_POINTER(u->internal));
        if (u->dir) {
            GtkWidget *b = gtk_button_new_from_icon_name("media-eject-symbolic", GTK_ICON_SIZE_MENU);
            gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
            gtk_widget_set_focus_on_click(b, FALSE);
            gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
            gtk_widget_set_tooltip_text(b, _("Unmount"));
            g_object_set_data_full(G_OBJECT(b), "dev", g_strdup(u->dev), g_free);
            g_signal_connect(b, "clicked", G_CALLBACK(usb_eject), w);
            gtk_box_pack_end(GTK_BOX(box), b, FALSE, FALSE, 0);
            /* open on click, drop target as the path bar buttons */
            g_object_set_data_full(G_OBJECT(row), "cocon-file",
                                   g_file_new_for_path(u->dir), g_object_unref);
            drop_setup(w, row);
        }
        gtk_widget_set_tooltip_text(label, u->tip);
        gtk_container_add(GTK_CONTAINER(row), box);
        gtk_container_add(GTK_CONTAINER(w->usb_list), row);
    }
    gtk_widget_show_all(w->usb_list);
    gtk_widget_set_visible(w->usb_list, devs != NULL);
    usb_select(w);
    GtkWidget *lb = find_list_box(w->sidebar);
    if (lb)
        gtk_list_box_invalidate_filter(GTK_LIST_BOX(lb));
}

static void usb_refresh(void) {
    GList *devs = usb_scan();
    for (GList *l = wins; l; l = l->next)
        usb_fill(l->data, devs);
    g_list_free_full(devs, (GDestroyNotify)usb_free);
}

static gboolean usb_timeout(gpointer d) {
    (void)d;
    usb_timer = 0;
    usb_refresh();
    return G_SOURCE_REMOVE;
}

/* /dev and /proc/mounts change in bursts on a plug: one scan after */
static void usb_changed(void) {
    if (usb_timer)
        g_source_remove(usb_timer);
    usb_timer = g_timeout_add(300, usb_timeout, NULL);
}

static void usb_dev_changed(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent ev, gpointer d) {
    (void)m;
    (void)o;
    (void)d;
    char *name = g_file_get_basename(f);
    if (ev == G_FILE_MONITOR_EVENT_CREATED || ev == G_FILE_MONITOR_EVENT_DELETED)
        if (g_str_has_prefix(name, "sd") || g_str_has_prefix(name, "mmcblk")) {
            if (ev == G_FILE_MONITOR_EVENT_DELETED)
                helper_clean();     /* the mount change rescans after */
            usb_changed();
        }
    g_free(name);
}

static void usb_mounts_changed(GUnixMountMonitor *m, gpointer d) {
    (void)m;
    (void)d;
    usb_changed();
}

/* The line before the bookmarks, when there are some (GTK refills its
 * list on every change) */
static gboolean bm_sep_update(gpointer data) {
    Win *w = data;
    gboolean any = FALSE;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(find_list_box(w->sidebar_bm)));
    for (GList *l = rows; l && !any; l = l->next)
        any = gtk_widget_get_visible(l->data) && sb_section(l->data) == SECTION_BOOKMARKS;
    g_list_free(rows);
    gtk_widget_set_visible(w->bm_sep, any);
    return G_SOURCE_REMOVE;
}

static void bm_changed(GtkContainer *c, GtkWidget *row, Win *w) {
    (void)c;
    (void)row;
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, bm_sep_update, w, NULL);
}

/* A new window: places and Computer, the USB drives, the bookmarks, in
 * one scrolled column */
static GtkWidget *usb_side(Win *w) {
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_style_context_add_class(gtk_widget_get_style_context(sw), "sidebar");
    gtk_style_context_add_class(gtk_widget_get_style_context(sw), "cocon-side");
    gtk_container_add(GTK_CONTAINER(sw), box);
    /* the viewport GTK adds is framed: a second line inside the window border */
    gtk_viewport_set_shadow_type(GTK_VIEWPORT(gtk_bin_get_child(GTK_BIN(sw))), GTK_SHADOW_NONE);
    w->sidebar_bm = sidebar_new(w);
    GtkWidget *sbs[] = { w->sidebar, w->sidebar_bm };
    for (int i = 0; i < 2; i++) {
        /* full height each, the column scrolls; GTK asks 280 px at least */
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sbs[i]), GTK_POLICY_NEVER, GTK_POLICY_NEVER);
        gtk_widget_set_size_request(sbs[i], -1, -1);
        GtkWidget *lb = find_list_box(sbs[i]);
        if (lb)
            gtk_list_box_set_filter_func(GTK_LIST_BOX(lb), sb_row_visible,
                                         GINT_TO_POINTER(i ? SB_BM_ONLY : SB_NO_BM), NULL);
    }
    gtk_box_pack_start(GTK_BOX(box), w->sidebar, FALSE, FALSE, 0);
    w->usb_list = gtk_list_box_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(w->usb_list), "cocon-usb");
    g_signal_connect(w->usb_list, "row-activated", G_CALLBACK(usb_activated), w);
    gtk_box_pack_start(GTK_BOX(box), w->usb_list, FALSE, FALSE, 0);
    w->bm_sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->bm_sep), "cocon-bm-sep");
    gtk_box_pack_start(GTK_BOX(box), w->bm_sep, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), w->sidebar_bm, FALSE, FALSE, 0);
    GtkWidget *lb = find_list_box(w->sidebar_bm);
    if (lb) {
        g_signal_connect(lb, "add", G_CALLBACK(bm_changed), w);
        g_signal_connect(lb, "remove", G_CALLBACK(bm_changed), w);
    }
    return sw;
}

/* At startup, for the user's instance only */
static void usb_init(void) {
    if (as_root || !g_file_test(CTRL_HELPER, G_FILE_TEST_IS_EXECUTABLE)
        || g_file_test(GVFS_UDISKS, G_FILE_TEST_EXISTS))
        return;
    usb_on = TRUE;
    helper_clean();     /* leftovers of a drive pulled out earlier */
    GFile *dev = g_file_new_for_path("/dev");
    GFileMonitor *m = g_file_monitor_directory(dev, G_FILE_MONITOR_NONE, NULL, NULL);
    if (m)      /* lives as long as the instance */
        g_signal_connect(m, "changed", G_CALLBACK(usb_dev_changed), NULL);
    g_object_unref(dev);
    g_signal_connect(g_unix_mount_monitor_get(), "mounts-changed",
                     G_CALLBACK(usb_mounts_changed), NULL);
}

/* ---------- search ---------- */

static void search_changed(GtkSearchEntry *e, Win *w) {
    const char *t = gtk_entry_get_text(GTK_ENTRY(e));
    g_free(w->search);
    w->search = *t ? g_utf8_casefold(t, -1) : NULL;
    if (w->filter) {
        gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(w->filter));
        if (w->search && gtk_tree_model_iter_n_children(w->filter, NULL) > 0) {
            GtkTreePath *p = gtk_tree_path_new_first();
            select_only(w, p);
            scroll_to(w, p);
            gtk_tree_path_free(p);
        }
    }
    status_later(w);
}

static void search_activate(GtkSearchEntry *e, Win *w) {
    (void)e;
    activate_selection(w, FALSE);
}

static void search_stop(GtkSearchEntry *e, Win *w) {
    (void)e;
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(w->search_bar), FALSE);
    gtk_widget_grab_focus(cur_view(w));
}

static void search_mode(GObject *bar, GParamSpec *ps, Win *w) {
    (void)ps;
    if (!gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(bar))
        && *gtk_entry_get_text(GTK_ENTRY(w->search_entry)))
        gtk_entry_set_text(GTK_ENTRY(w->search_entry), "");
}

/* ---------- keyboard ---------- */

static gboolean desk_key(GtkWidget *win, GdkEventKey *ev, Win *w);

static gboolean on_key(GtkWidget *win, GdkEventKey *ev, Win *w) {
    if (w->desktop)
        return desk_key(win, ev, w);
    guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
    guint k = gdk_keyval_to_lower(ev->keyval);
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(win));
    gboolean editing = focus && GTK_IS_EDITABLE(focus);
    gboolean location = strcmp(gtk_stack_get_visible_child_name(
                                   GTK_STACK(w->path_stack)), "entry") == 0;

    if (mods == GDK_CONTROL_MASK) {
        switch (k) {
        case GDK_KEY_l: location_show(w, NULL); return TRUE;
        case GDK_KEY_d: act_bookmark(w); return TRUE;
        case GDK_KEY_f:
            gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(w->search_bar),
                !gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar)));
            return TRUE;
        case GDK_KEY_h: set_hidden(!cfg.show_hidden); return TRUE;
        case GDK_KEY_m: set_menubar(!cfg.show_menubar); return TRUE;
        case GDK_KEY_n: win_new(w->dir); return TRUE;
        case GDK_KEY_w: gtk_window_close(GTK_WINDOW(win)); return TRUE;
        case GDK_KEY_q:
            for (GList *l = g_list_copy(wins), *i = l; i; i = i->next)
                if (!((Win *)i->data)->desktop)
                    gtk_window_close(GTK_WINDOW(((Win *)i->data)->window));
            return TRUE;
        case GDK_KEY_r: load_dir(w); return TRUE;
        case GDK_KEY_1: set_view(w, FALSE); return TRUE;
        case GDK_KEY_2: set_view(w, TRUE); return TRUE;
        case GDK_KEY_plus: case GDK_KEY_equal: case GDK_KEY_KP_Add: zoom(1); return TRUE;
        case GDK_KEY_minus: case GDK_KEY_KP_Subtract: zoom(-1); return TRUE;
        case GDK_KEY_0: case GDK_KEY_KP_0: zoom(0); return TRUE;
        }
    }
    if (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && k == GDK_KEY_n) {
        act_new_folder(w);
        return TRUE;
    }
    if (mods == GDK_MOD1_MASK) {
        switch (ev->keyval) {
        case GDK_KEY_Left: go_back(w); return TRUE;
        case GDK_KEY_Right: go_forward(w); return TRUE;
        case GDK_KEY_Up: go_up(w); return TRUE;
        case GDK_KEY_Home: go_home(w); return TRUE;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter:
            if (!editing) {
                act_props(w);
                return TRUE;
            }
        }
    }
    if (mods == 0) {
        switch (ev->keyval) {
        case GDK_KEY_F5: load_dir(w); return TRUE;
        case GDK_KEY_F4: open_terminal(w); return TRUE;
        case GDK_KEY_Escape:
            if (location) {
                location_hide(w);
                gtk_widget_grab_focus(cur_view(w));
            } else if (gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar))) {
                search_stop(NULL, w);
            } else {
                sel_none(w);
            }
            return TRUE;
        }
    }
    if (editing)
        return FALSE;

    if (mods == 0 || mods == GDK_SHIFT_MASK) {
        switch (ev->keyval) {
        case GDK_KEY_BackSpace: if (!mods) { go_up(w); return TRUE; } break;
        case GDK_KEY_Delete: case GDK_KEY_KP_Delete:
            mods ? act_delete(w) : act_trash(w);
            return TRUE;
        case GDK_KEY_F2: act_rename(w); return TRUE;
        case GDK_KEY_Menu: case GDK_KEY_F10:
            if (ev->keyval == GDK_KEY_F10 && !mods)
                break;
            {
                GList *s = sel_paths(w);
                s ? item_menu(w, (GdkEvent *)ev) : bg_menu(w, (GdkEvent *)ev);
                paths_free(s);
            }
            return TRUE;
        }
    }
    if (mods == GDK_CONTROL_MASK) {
        switch (k) {
        case GDK_KEY_a: sel_all(w); return TRUE;
        case GDK_KEY_c: clip_set(w, FALSE); return TRUE;
        case GDK_KEY_x: clip_set(w, TRUE); return TRUE;
        case GDK_KEY_v: paste_into(w, w->dir); return TRUE;
        }
    }
    if (!(mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK))
        && (ev->keyval == GDK_KEY_slash || ev->keyval == GDK_KEY_asciitilde)) {
        location_show(w, ev->keyval == GDK_KEY_slash ? "/" : "~/");
        return TRUE;
    }
    /* Type-ahead search, but Enter belongs to the view: the search entry
     * would take it too ("activate") and open the selection twice. */
    if (focus == cur_view(w) && ev->keyval != GDK_KEY_Return
        && ev->keyval != GDK_KEY_KP_Enter && ev->keyval != GDK_KEY_ISO_Enter)
        return gtk_search_bar_handle_event(GTK_SEARCH_BAR(w->search_bar), (GdkEvent *)ev);
    return FALSE;
}

/* ---------- header menu actions ---------- */

static void a_new_folder(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; act_new_folder(d); }
static void a_new_file(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; act_new_file(d); }
static void a_new_window(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; win_new(((Win *)d)->dir); }
static void a_terminal(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; open_terminal(d); }
static void a_root(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; act_root(d); }
static void a_zoom_in(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; (void)d; zoom(1); }
static void a_zoom_out(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; (void)d; zoom(-1); }
static void a_back(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; go_back(d); }
static void a_forward(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; go_forward(d); }
static void a_parent(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; go_up(d); }
static void a_home(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; go_home(d); }
static void a_reload(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; load_dir(d); }
static void a_cut(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; clip_set(d, TRUE); }
static void a_copy(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; clip_set(d, FALSE); }
static void a_paste(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; paste_into(d, ((Win *)d)->dir); }
static void a_select_all(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; sel_all(d); }
static void a_close_window(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)v;
    gtk_window_close(GTK_WINDOW(((Win *)d)->window));
}
static void a_close_all(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)v;
    for (GList *l = g_list_copy(wins), *i = l; i; i = i->next) {
        Win *w = i->data;
        if (!w->desktop)
            gtk_window_close(GTK_WINDOW(w->window));
    }
    g_list_free(l);
}
static void a_view_grid(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; set_view(d, FALSE); }
static void a_view_list(GSimpleAction *a, GVariant *v, gpointer d) { (void)a; (void)v; set_view(d, TRUE); }

static void a_hidden(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)d;
    set_hidden(g_variant_get_boolean(v));
}

static void a_menubar(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)d;
    set_menubar(g_variant_get_boolean(v));
}

static void a_sort(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)d;
    for (int i = 0; i < N_SORT; i++)
        if (strcmp(g_variant_get_string(v, NULL), sort_names[i]) == 0)
            set_sort(i, cfg.sort_desc);
}

static void a_reverse(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)d;
    set_sort(cfg.sort, g_variant_get_boolean(v));
}

static void a_about(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)v;
    const char *authors[] = { "Christophe Lincoln <pankso@slitaz.org>", NULL };
    gtk_show_about_dialog(GTK_WINDOW(((Win *)d)->window),
        "program-name", "Cocon Files", "version", VERSION,
        "logo-icon-name", "cocon-files",
        "comments", _("Simple and fast file manager for SliTaz"),
        "website", "https://slitaz.org", "license-type", GTK_LICENSE_BSD,
        "authors", authors, NULL);
}

static void a_connect(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)v;
    act_connect(d);
}

static void a_bookmark(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)v;
    act_bookmark(d);
}

static const GActionEntry win_actions[] = {
    { "new-folder", a_new_folder, NULL, NULL, NULL, { 0 } },
    { "new-file", a_new_file, NULL, NULL, NULL, { 0 } },
    { "new-window", a_new_window, NULL, NULL, NULL, { 0 } },
    { "terminal", a_terminal, NULL, NULL, NULL, { 0 } },
    { "root", a_root, NULL, NULL, NULL, { 0 } },
    { "back", a_back, NULL, NULL, NULL, { 0 } },
    { "forward", a_forward, NULL, NULL, NULL, { 0 } },
    { "parent", a_parent, NULL, NULL, NULL, { 0 } },
    { "home", a_home, NULL, NULL, NULL, { 0 } },
    { "reload", a_reload, NULL, NULL, NULL, { 0 } },
    { "cut", a_cut, NULL, NULL, NULL, { 0 } },
    { "copy", a_copy, NULL, NULL, NULL, { 0 } },
    { "paste", a_paste, NULL, NULL, NULL, { 0 } },
    { "select-all", a_select_all, NULL, NULL, NULL, { 0 } },
    { "close-window", a_close_window, NULL, NULL, NULL, { 0 } },
    { "close-all", a_close_all, NULL, NULL, NULL, { 0 } },
    { "view-grid", a_view_grid, NULL, NULL, NULL, { 0 } },
    { "view-list", a_view_list, NULL, NULL, NULL, { 0 } },
    { "zoom-in", a_zoom_in, NULL, NULL, NULL, { 0 } },
    { "zoom-out", a_zoom_out, NULL, NULL, NULL, { 0 } },
    { "hidden", NULL, NULL, "false", a_hidden, { 0 } },
    { "menubar", NULL, NULL, "true", a_menubar, { 0 } },
    { "sort", NULL, "s", "'name'", a_sort, { 0 } },
    { "reverse", NULL, NULL, "false", a_reverse, { 0 } },
    { "about", a_about, NULL, NULL, NULL, { 0 } },
    { "connect", a_connect, NULL, NULL, NULL, { 0 } },
    { "bookmark", a_bookmark, NULL, NULL, NULL, { 0 } },
};

static GMenuModel *header_menu(void) {
    GMenu *m = g_menu_new(), *s;
    GMenuItem *it;

    s = g_menu_new();
    it = g_menu_item_new(_("Zoom Out"), "win.zoom-out");
    g_menu_item_set_attribute(it, "verb-icon", "s", "zoom-out-symbolic");
    g_menu_append_item(s, it);
    g_object_unref(it);
    it = g_menu_item_new(_("Zoom In"), "win.zoom-in");
    g_menu_item_set_attribute(it, "verb-icon", "s", "zoom-in-symbolic");
    g_menu_append_item(s, it);
    g_object_unref(it);
    it = g_menu_item_new_section(NULL, G_MENU_MODEL(s));
    g_menu_item_set_attribute(it, "display-hint", "s", "horizontal-buttons");
    g_menu_append_item(m, it);
    g_object_unref(it);
    g_object_unref(s);

    s = g_menu_new();
    g_menu_append(s, _("New _Folder…"), "win.new-folder");
    g_menu_append(s, _("New _Empty File…"), "win.new-file");
    g_menu_append(s, _("New _Window"), "win.new-window");
    g_menu_append(s, _("Open _Terminal Here"), "win.terminal");
    if (can_root())
        g_menu_append(s, _("Open as _Root"), "win.root");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);

    s = g_menu_new();
    g_menu_append(s, _("Add to _Bookmarks"), "win.bookmark");
    g_menu_append(s, _("Connect to _Server…"), "win.connect");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);

    s = g_menu_new();
    g_menu_append(s, _("Show _Hidden Files"), "win.hidden");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);

    s = g_menu_new();
    g_menu_append(s, _("Sort by _Name"), "win.sort::name");
    g_menu_append(s, _("Sort by _Size"), "win.sort::size");
    g_menu_append(s, _("Sort by _Date"), "win.sort::mtime");
    g_menu_append(s, _("Sort by _Type"), "win.sort::type");
    g_menu_append(s, _("_Reversed Order"), "win.reverse");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);

    s = g_menu_new();
    g_menu_append(s, _("_About Cocon Files"), "win.about");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    return G_MENU_MODEL(m);
}

static GMenuModel *menubar_model(void) {
    GMenu *bar = g_menu_new(), *menu, *sort;

    menu = g_menu_new();
    g_menu_append(menu, _("New _Folder…"), "win.new-folder");
    g_menu_append(menu, _("New _Empty File…"), "win.new-file");
    g_menu_append(menu, _("New _Window"), "win.new-window");
    g_menu_append(menu, _("Open _Terminal Here"), "win.terminal");
    if (can_root())
        g_menu_append(menu, _("Open as _Root"), "win.root");
    g_menu_append(menu, _("Close _Window"), "win.close-window");
    g_menu_append(menu, _("Close _All Windows"), "win.close-all");
    g_menu_append_submenu(bar, _("_File"), G_MENU_MODEL(menu));
    g_object_unref(menu);

    menu = g_menu_new();
    g_menu_append(menu, _("Cu_t"), "win.cut");
    g_menu_append(menu, _("_Copy"), "win.copy");
    g_menu_append(menu, _("_Paste"), "win.paste");
    g_menu_append(menu, _("Select _All"), "win.select-all");
    g_menu_append_submenu(bar, _("_Edit"), G_MENU_MODEL(menu));
    g_object_unref(menu);

    menu = g_menu_new();
    g_menu_append(menu, _("Grid View"), "win.view-grid");
    g_menu_append(menu, _("List View"), "win.view-list");
    g_menu_append(menu, _("Show _Hidden Files"), "win.hidden");
    g_menu_append(menu, _("Reload"), "win.reload");
    sort = g_menu_new();
    g_menu_append(sort, _("Sort by _Name"), "win.sort::name");
    g_menu_append(sort, _("Sort by _Size"), "win.sort::size");
    g_menu_append(sort, _("Sort by _Date"), "win.sort::mtime");
    g_menu_append(sort, _("Sort by _Type"), "win.sort::type");
    g_menu_append(sort, _("_Reversed Order"), "win.reverse");
    g_menu_append_submenu(menu, _("_Sort"), G_MENU_MODEL(sort));
    g_object_unref(sort);
    g_menu_append(menu, _("Zoom _In"), "win.zoom-in");
    g_menu_append(menu, _("Zoom _Out"), "win.zoom-out");
    g_menu_append(menu, _("Show _Menubar"), "win.menubar");
    g_menu_append_submenu(bar, _("_View"), G_MENU_MODEL(menu));
    g_object_unref(menu);

    menu = g_menu_new();
    g_menu_append(menu, _("Back"), "win.back");
    g_menu_append(menu, _("Forward"), "win.forward");
    g_menu_append(menu, _("Parent Folder"), "win.parent");
    g_menu_append(menu, _("Home"), "win.home");
    g_menu_append(menu, _("Connect to _Server…"), "win.connect");
    g_menu_append_submenu(bar, _("_Go"), G_MENU_MODEL(menu));
    g_object_unref(menu);

    menu = g_menu_new();
    g_menu_append(menu, _("Add to _Bookmarks"), "win.bookmark");
    g_menu_append_submenu(bar, _("_Bookmarks"), G_MENU_MODEL(menu));
    g_object_unref(menu);

    menu = g_menu_new();
    g_menu_append(menu, _("_About Cocon Files"), "win.about");
    g_menu_append_submenu(bar, _("_Help"), G_MENU_MODEL(menu));
    g_object_unref(menu);

    return G_MENU_MODEL(bar);
}

/* ---------- window ---------- */

static void col_clicked(GtkTreeViewColumn *c, Win *w) {
    (void)w;
    int s = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(c), "cocon-sort"));
    set_sort(s, s == cfg.sort ? !cfg.sort_desc : FALSE);
}

static GtkTreeViewColumn *list_column(Win *w, const char *title, int sort, int col,
                                      gboolean expand, float xalign) {
    GtkCellRenderer *r = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c = gtk_tree_view_column_new();
    gtk_tree_view_column_set_title(c, title);
    if (sort == SORT_NAME) {
        GtkCellRenderer *p = gtk_cell_renderer_pixbuf_new();
        gtk_cell_renderer_set_padding(p, 4, 2);
        gtk_tree_view_column_pack_start(c, p, FALSE);
        gtk_tree_view_column_add_attribute(c, p, "pixbuf", COL_SMALL);
    }
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, "xalign", xalign, NULL);
    gtk_cell_renderer_set_padding(r, 6, 0);
    gtk_tree_view_column_pack_start(c, r, TRUE);
    gtk_tree_view_column_add_attribute(c, r, "text", col);
    gtk_tree_view_column_set_expand(c, expand);
    gtk_tree_view_column_set_resizable(c, TRUE);
    gtk_tree_view_column_set_clickable(c, TRUE);
    gtk_tree_view_column_set_min_width(c, expand ? 200 : 80);
    g_object_set_data(G_OBJECT(c), "cocon-sort", GINT_TO_POINTER(sort));
    g_signal_connect(c, "clicked", G_CALLBACK(col_clicked), w);
    gtk_tree_view_append_column(GTK_TREE_VIEW(w->tree_view), c);
    w->cols[sort] = c;
    return c;
}

static void view_signals(Win *w, GtkWidget *v) {
    gtk_widget_add_events(v, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK
                          | GDK_BUTTON_MOTION_MASK | GDK_SCROLL_MASK);
    g_signal_connect(v, "button-press-event", G_CALLBACK(view_press), w);
    g_signal_connect(v, "button-release-event", G_CALLBACK(view_release), w);
    g_signal_connect(v, "motion-notify-event", G_CALLBACK(view_motion), w);
    g_signal_connect(v, "scroll-event", G_CALLBACK(view_scroll), w);
    g_signal_connect(v, "drag-begin", G_CALLBACK(drag_begin), w);
    g_signal_connect(v, "drag-data-get", G_CALLBACK(drag_data_get), w);
    drop_setup(w, v);
}

static void setup_views(Win *w) {
    w->icon_view = gtk_icon_view_new();
    GtkIconView *iv = GTK_ICON_VIEW(w->icon_view);
    gtk_icon_view_set_selection_mode(iv, GTK_SELECTION_MULTIPLE);
    gtk_icon_view_set_margin(iv, 12);
    gtk_icon_view_set_item_padding(iv, 6);
    gtk_icon_view_set_row_spacing(iv, 6);
    gtk_icon_view_set_column_spacing(iv, 6);
    gtk_icon_view_set_spacing(iv, 4);
    w->icon_pix = gtk_cell_renderer_pixbuf_new();
    w->icon_text = gtk_cell_renderer_text_new();
    g_object_set(w->icon_text, "alignment", PANGO_ALIGN_CENTER, "xalign", 0.5,
                 "yalign", 0.0, "ellipsize", PANGO_ELLIPSIZE_MIDDLE,
                 "wrap-mode", PANGO_WRAP_WORD_CHAR, NULL);
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(iv), w->icon_pix, FALSE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(iv), w->icon_pix, "pixbuf", COL_ICON);
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(iv), w->icon_text, FALSE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(iv), w->icon_text, "text", COL_NAME);
    gtk_widget_set_has_tooltip(w->icon_view, TRUE);
    g_signal_connect(iv, "query-tooltip", G_CALLBACK(iv_tooltip), w);
    g_signal_connect(iv, "item-activated", G_CALLBACK(item_activated), w);
    g_signal_connect(iv, "selection-changed", G_CALLBACK(selection_changed), w);
    view_signals(w, w->icon_view);

    w->tree_view = gtk_tree_view_new();
    GtkTreeView *tv = GTK_TREE_VIEW(w->tree_view);
    gtk_tree_view_set_enable_search(tv, FALSE);
    gtk_tree_view_set_rubber_banding(tv, TRUE);
    gtk_tree_selection_set_mode(gtk_tree_view_get_selection(tv), GTK_SELECTION_MULTIPLE);
    list_column(w, _("Name"), SORT_NAME, COL_NAME, TRUE, 0);
    list_column(w, _("Size"), SORT_SIZE, COL_SIZE_STR, FALSE, 1);
    list_column(w, _("Type"), SORT_TYPE, COL_TYPE_STR, FALSE, 0);
    list_column(w, _("Modified"), SORT_MTIME, COL_DATE_STR, FALSE, 0);
    g_signal_connect(tv, "row-activated", G_CALLBACK(row_activated), w);
    g_signal_connect(gtk_tree_view_get_selection(tv), "changed",
                     G_CALLBACK(selection_changed), w);
    view_signals(w, w->tree_view);
    apply_zoom(w);
}

static gboolean win_delete(GtkWidget *win, GdkEvent *ev, Win *w) {
    (void)ev;
    if (w->desktop)
        return TRUE;
    if (!gtk_window_is_maximized(GTK_WINDOW(win)))
        gtk_window_get_size(GTK_WINDOW(win), &cfg.width, &cfg.height);
    cfg.sidebar = gtk_paned_get_position(GTK_PANED(w->paned));
    cfg_save();
    return FALSE;
}

/* Drop every handler that carries w, on the widget and its children. */
static void win_unhook(GtkWidget *wid, gpointer w) {
    g_signal_handlers_disconnect_by_data(wid, w);
    if (GTK_IS_CONTAINER(wid))
        gtk_container_forall(GTK_CONTAINER(wid), win_unhook, w);
}

/* A closed window frees its model and thumbnails: give the freed heap
 * back to the system once the widgets are gone too. */
static gboolean trim_idle(gpointer u) {
    (void)u;
    malloc_trim(0);
    return G_SOURCE_REMOVE;
}

/* GTK destroys the children after this handler: by then w is freed, so
 * unhook them first. The icon view also needs its model unset while its
 * cell area is alive, or destroying it with a selection crashes GTK. */
static void win_destroy(GtkWidget *win, Win *w) {
    g_timeout_add_seconds(1, trim_idle, NULL);
    win_unhook(win, w);
    if (w->tree_view) {
        g_signal_handlers_disconnect_by_data(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(w->tree_view)), w);
        gtk_tree_view_set_model(GTK_TREE_VIEW(w->tree_view), NULL);
    }
    if (w->icon_view)
        gtk_icon_view_set_model(GTK_ICON_VIEW(w->icon_view), NULL);
    wins = g_list_remove(wins, w);
    if (w->load_cancel) {
        g_cancellable_cancel(w->load_cancel);
        g_object_unref(w->load_cancel);
    }
    monitor_stop(w);
    dnd_reset(w);
    dnd_scroll_stop(w);
    pending_clear(w);
    if (w->load_timer)
        g_source_remove(w->load_timer);
    if (w->status_idle)
        g_source_remove(w->status_idle);
    g_clear_object(&w->filter);
    g_clear_object(&w->store);
    g_clear_object(&w->dir);
    g_clear_object(&w->trail);
    g_clear_object(&w->fs_file);
    files_free(w->back);
    files_free(w->fwd);
    g_hash_table_destroy(w->rows);
    if (w == desk)
        desk = NULL;
    if (w->dk_sel)
        g_hash_table_destroy(w->dk_sel);
    g_free(w->search);
    g_free(w->select_after);
    g_free(w->error);
    g_free(w->fs_id);
    g_free(w);
}

static GtkWidget *icon_button(const char *icon, const char *tip) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(b, tip);
    gtk_widget_set_focus_on_click(b, FALSE);
    return b;
}

static void view_toggle(GtkButton *b, Win *w) {
    (void)b;
    set_view(w, !w->list);
}

static Win *win_new(GFile *loc) {
    Win *w = g_new0(Win, 1);
    w->id = ++win_seq;
    w->list = cfg.list_view;
    w->anchor = -1;
    w->rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

    w->window = gtk_application_window_new(app);
    gtk_widget_set_name(w->window, "cocon-files");
    gtk_window_set_default_size(GTK_WINDOW(w->window), cfg.width, cfg.height);
    gtk_window_set_icon_name(GTK_WINDOW(w->window), "cocon-files");
    g_action_map_add_action_entries(G_ACTION_MAP(w->window), win_actions,
                                    G_N_ELEMENTS(win_actions), w);
    action_state(w, "hidden", g_variant_new_boolean(cfg.show_hidden));
    action_state(w, "menubar", g_variant_new_boolean(cfg.show_menubar));
    action_state(w, "sort", g_variant_new_string(sort_names[cfg.sort]));
    action_state(w, "reverse", g_variant_new_boolean(cfg.sort_desc));

    /* header bar: back/forward | path bar | search, view, menu */
    GtkWidget *hb = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hb), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(w->window), hb);
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(nav), "linked");
    w->back_btn = icon_button("go-previous-symbolic", _("Back"));
    w->fwd_btn = icon_button("go-next-symbolic", _("Forward"));
    g_signal_connect_swapped(w->back_btn, "clicked", G_CALLBACK(go_back), w);
    g_signal_connect_swapped(w->fwd_btn, "clicked", G_CALLBACK(go_forward), w);
    gtk_box_pack_start(GTK_BOX(nav), w->back_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav), w->fwd_btn, FALSE, FALSE, 0);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), nav);

    w->path_stack = gtk_stack_new();
    gtk_stack_set_hhomogeneous(GTK_STACK(w->path_stack), FALSE);
    w->pathbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->pathbar), "linked");
    gtk_style_context_add_class(gtk_widget_get_style_context(w->pathbar), "cocon-pathbar");
    gtk_widget_set_halign(w->pathbar, GTK_ALIGN_CENTER);
    w->location = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(w->location), 48);
    g_signal_connect(w->location, "activate", G_CALLBACK(location_activate), w);
    g_signal_connect(w->location, "focus-out-event", G_CALLBACK(location_focus_out), w);
    gtk_stack_add_named(GTK_STACK(w->path_stack), w->pathbar, "bar");
    gtk_stack_add_named(GTK_STACK(w->path_stack), w->location, "entry");
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(hb), w->path_stack);

    GtkWidget *menu_btn = gtk_menu_button_new();
    gtk_button_set_image(GTK_BUTTON(menu_btn),
        gtk_image_new_from_icon_name("open-menu-symbolic", GTK_ICON_SIZE_BUTTON));
    GMenuModel *mm = header_menu();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_btn), mm);
    g_object_unref(mm);
    gtk_widget_set_focus_on_click(menu_btn, FALSE);
    GtkWidget *view_btn = gtk_button_new();
    w->view_img = gtk_image_new_from_icon_name(
        w->list ? "view-grid-symbolic" : "view-list-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_button_set_image(GTK_BUTTON(view_btn), w->view_img);
    gtk_widget_set_tooltip_text(view_btn, _("Grid or list (Ctrl+1, Ctrl+2)"));
    gtk_widget_set_focus_on_click(view_btn, FALSE);
    g_signal_connect(view_btn, "clicked", G_CALLBACK(view_toggle), w);
    w->search_btn = gtk_toggle_button_new();
    gtk_button_set_image(GTK_BUTTON(w->search_btn),
        gtk_image_new_from_icon_name("edit-find-symbolic", GTK_ICON_SIZE_BUTTON));
    gtk_widget_set_tooltip_text(w->search_btn, _("Search (Ctrl+F)"));
    gtk_widget_set_focus_on_click(w->search_btn, FALSE);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), menu_btn);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), view_btn);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), w->search_btn);

    /* body */
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    if (as_root) {
        GtkWidget *rb = gtk_label_new(_("Root"));
        gtk_style_context_add_class(gtk_widget_get_style_context(rb), "cocon-root");
        gtk_box_pack_start(GTK_BOX(vbox), rb, FALSE, FALSE, 0);
    }
    GMenuModel *bar_model = menubar_model();
    w->menubar = gtk_menu_bar_new_from_model(bar_model);
    g_object_unref(bar_model);
    gtk_box_pack_start(GTK_BOX(vbox), w->menubar, FALSE, FALSE, 0);
    w->search_bar = gtk_search_bar_new();
    w->search_entry = gtk_search_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(w->search_entry), 36);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->search_entry), "cocon-search");
    gtk_container_add(GTK_CONTAINER(w->search_bar), w->search_entry);
    gtk_search_bar_connect_entry(GTK_SEARCH_BAR(w->search_bar), GTK_ENTRY(w->search_entry));
    g_object_bind_property(w->search_btn, "active", w->search_bar, "search-mode-enabled",
                           G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    g_signal_connect(w->search_entry, "search-changed", G_CALLBACK(search_changed), w);
    g_signal_connect(w->search_entry, "activate", G_CALLBACK(search_activate), w);
    g_signal_connect(w->search_entry, "stop-search", G_CALLBACK(search_stop), w);
    g_signal_connect(w->search_bar, "notify::search-mode-enabled", G_CALLBACK(search_mode), w);
    gtk_box_pack_start(GTK_BOX(vbox), w->search_bar, FALSE, FALSE, 0);

    w->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(vbox), w->paned, TRUE, TRUE, 0);
    w->sidebar = sidebar_new(w);
    GtkWidget *side = w->sidebar;
    if (usb_on) {
        side = usb_side(w);
    } else {
        GtkWidget *lb = find_list_box(w->sidebar);
        if (lb)
            gtk_list_box_set_filter_func(GTK_LIST_BOX(lb), sb_row_visible,
                                         GINT_TO_POINTER(SB_ALL), NULL);
    }
    gtk_paned_pack1(GTK_PANED(w->paned), side, FALSE, FALSE);

    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *overlay = gtk_overlay_new();
    w->stack = gtk_stack_new();
    setup_views(w);
    w->icon_sw = gtk_scrolled_window_new(NULL, NULL);
    w->list_sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(w->icon_sw), w->icon_view);
    gtk_container_add(GTK_CONTAINER(w->list_sw), w->tree_view);
    gtk_stack_add_named(GTK_STACK(w->stack), w->icon_sw, "grid");
    gtk_stack_add_named(GTK_STACK(w->stack), w->list_sw, "list");
    gtk_container_add(GTK_CONTAINER(overlay), w->stack);
    w->status = gtk_label_new("");
    gtk_widget_set_halign(w->status, GTK_ALIGN_END);
    gtk_widget_set_valign(w->status, GTK_ALIGN_END);
    gtk_label_set_ellipsize(GTK_LABEL(w->status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(w->status), 60);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->status), "background");
    gtk_style_context_add_class(gtk_widget_get_style_context(w->status), "cocon-status");
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), w->status);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), w->status, TRUE);
    w->empty = gtk_label_new("");
    gtk_widget_set_halign(w->empty, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(w->empty, GTK_ALIGN_CENTER);
    gtk_label_set_line_wrap(GTK_LABEL(w->empty), TRUE);
    gtk_label_set_justify(GTK_LABEL(w->empty), GTK_JUSTIFY_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->empty), "cocon-empty");
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), w->empty);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), w->empty, TRUE);
    /* trash view: a bar on top to empty it at once */
    w->trash_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->trash_bar), "cocon-trash");
    gtk_box_pack_start(GTK_BOX(w->trash_bar), gtk_image_new_from_icon_name(
        "user-trash-symbolic", GTK_ICON_SIZE_MENU), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(w->trash_bar), gtk_label_new(_("Trash")), FALSE, FALSE, 0);
    w->trash_btn = gtk_button_new_with_mnemonic(_("_Empty Trash"));
    gtk_style_context_add_class(gtk_widget_get_style_context(w->trash_btn),
                                "destructive-action");
    g_signal_connect_swapped(w->trash_btn, "clicked", G_CALLBACK(empty_trash), w);
    gtk_box_pack_end(GTK_BOX(w->trash_bar), w->trash_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), w->trash_bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), overlay, TRUE, TRUE, 0);
    w->ops_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->ops_box), "cocon-ops");
    gtk_box_pack_start(GTK_BOX(right), w->ops_box, FALSE, FALSE, 0);
    gtk_paned_pack2(GTK_PANED(w->paned), right, TRUE, FALSE);
    gtk_paned_set_position(GTK_PANED(w->paned), cfg.sidebar);
    gtk_container_add(GTK_CONTAINER(w->window), vbox);

    g_signal_connect(w->window, "key-press-event", G_CALLBACK(on_key), w);
    g_signal_connect(w->window, "delete-event", G_CALLBACK(win_delete), w);
    g_signal_connect(w->window, "destroy", G_CALLBACK(win_destroy), w);
    wins = g_list_append(wins, w);

    gtk_widget_show_all(w->window);
    gtk_widget_set_visible(w->menubar, cfg.show_menubar);
    gtk_widget_hide(w->ops_box);
    gtk_widget_hide(w->empty);
    gtk_widget_hide(w->trash_bar);
    if (w->usb_list) {
        GList *devs = usb_scan();
        usb_fill(w, devs);
        g_list_free_full(devs, (GDestroyNotify)usb_free);
        bm_sep_update(w);
    }
    gtk_stack_set_visible_child(GTK_STACK(w->stack), w->list ? w->list_sw : w->icon_sw);
    gtk_stack_set_visible_child_name(GTK_STACK(w->path_stack), "bar");

    GFile *dir = loc ? g_object_ref(loc) : g_file_new_for_path(g_get_home_dir());
    GFileType t = g_file_query_file_type(dir, G_FILE_QUERY_INFO_NONE, NULL);
    if (t != G_FILE_TYPE_DIRECTORY && t != G_FILE_TYPE_MOUNTABLE && t != G_FILE_TYPE_UNKNOWN) {
        GFile *p = g_file_get_parent(dir);
        if (p) {
            char *name = g_file_get_basename(dir);
            g_object_unref(dir);
            dir = p;
            win_open(w, dir, FALSE);
            g_free(w->select_after);
            w->select_after = name;
            goto done;
        }
    }
    win_open(w, dir, FALSE);
done:
    g_object_unref(dir);
    gtk_widget_grab_focus(cur_view(w));
    gtk_window_present(GTK_WINDOW(w->window));
    return w;
}

/* ---------- desktop ---------- */

#define DESK_CELL_W  96
#define DESK_PAD     6
#define DESK_MARGIN  12

enum { WP_FILL, WP_FIT, WP_CENTER, WP_TILE, WP_STRETCH, WP_COLOR, N_WP };
static const char *wp_modes[] = { "fill", "fit", "center", "tile", "stretch", "color" };

static struct {
    char *wallpaper;
    int mode;
    GdkRGBA color;
} dcfg;

static GList *desk_bgs;         /* wallpaper-only windows, other monitors */
static gboolean desktop_mode;   /* --desktop given to the primary instance */

static int wp_mode(const char *s) {
    /* pcmanfm names: crop and screen both fill the screen */
    if (s && (strcmp(s, "crop") == 0 || strcmp(s, "screen") == 0))
        return WP_FILL;
    for (int i = 0; s && i < N_WP; i++)
        if (strcmp(s, wp_modes[i]) == 0)
            return i;
    return WP_FILL;
}

#ifndef WALLDIR
#define WALLDIR "/usr/share/cocon/wallpapers"
#endif

/* Fresh account: our own SliTaz wallpaper matching the GTK theme in use
 * (SliTaz-Dark by default), the same values cocon-ctrl dark mode writes. */
static void desk_cfg_default(void) {
    GtkSettings *s = gtk_settings_get_default();
    char *name = NULL;
    if (s)
        g_object_get(s, "gtk-theme-name", &name, NULL);
    gboolean dark = !name || strstr(name, "Dark") || strstr(name, "dark");
    g_free(name);
    dcfg.wallpaper = g_strdup(dark ? WALLDIR "/slitaz-dark.jpg"
                                   : WALLDIR "/slitaz-light.jpg");
    dcfg.mode = WP_FILL;
    gdk_rgba_parse(&dcfg.color, dark ? "#0b0d10" : "#000000");
}

/* [desktop] in files.conf; first run: take the user's pcmanfm desktop
 * settings, so switching keeps the same wallpaper, else our default. */
static void desk_cfg_load(void) {
    GKeyFile *kf = g_key_file_new();
    char *p = cfg_path(), *s;
    const char *grp = "desktop", *kmode = "wallpaper-mode", *kbg = "background";
    gboolean ok = g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)
                  && g_key_file_has_group(kf, "desktop");
    const char *profiles[] = { "default", "LXDE" };
    for (int i = 0; !ok && i < 2; i++) {
        char *pp = g_build_filename(g_get_user_config_dir(), "pcmanfm", profiles[i],
                                    "desktop-items-0.conf", NULL);
        ok = g_key_file_load_from_file(kf, pp, G_KEY_FILE_NONE, NULL);
        g_free(pp);
        grp = "*";
        kmode = "wallpaper_mode";
        kbg = "desktop_bg";
    }
    g_free(dcfg.wallpaper);
    dcfg.wallpaper = NULL;
    if (!ok) {
        desk_cfg_default();
        g_key_file_free(kf);
        g_free(p);
        return;
    }
    dcfg.wallpaper = g_key_file_get_string(kf, grp, "wallpaper", NULL);
    s = g_key_file_get_string(kf, grp, kmode, NULL);
    dcfg.mode = wp_mode(s);
    g_free(s);
    s = g_key_file_get_string(kf, grp, kbg, NULL);
    if (!s || !gdk_rgba_parse(&dcfg.color, s))
        gdk_rgba_parse(&dcfg.color, "#22252b");
    g_free(s);
    g_key_file_free(kf);
    g_free(p);
}

static GdkPixbuf *wp_load(void) {
    if (dcfg.mode == WP_COLOR || !dcfg.wallpaper || !*dcfg.wallpaper)
        return NULL;
    GError *e = NULL;
    GdkPixbuf *pix = gdk_pixbuf_new_from_file(dcfg.wallpaper, &e);
    if (!pix) {
        g_printerr("cocon-files: wallpaper: %s\n", e->message);
        g_error_free(e);
    }
    return pix;
}

static void wp_render(cairo_t *cr, GdkPixbuf *pix, int W, int H) {
    gdk_cairo_set_source_rgba(cr, &dcfg.color);
    cairo_paint(cr);
    if (!pix)
        return;
    int iw = gdk_pixbuf_get_width(pix), ih = gdk_pixbuf_get_height(pix);
    double sx = 1, sy = 1;
    if (dcfg.mode == WP_FILL)
        sx = sy = MAX((double)W / iw, (double)H / ih);
    else if (dcfg.mode == WP_FIT)
        sx = sy = MIN((double)W / iw, (double)H / ih);
    else if (dcfg.mode == WP_STRETCH)
        sx = (double)W / iw, sy = (double)H / ih;
    cairo_save(cr);
    if (dcfg.mode != WP_TILE)
        cairo_translate(cr, (int)((W - iw * sx) / 2), (int)((H - ih * sy) / 2));
    cairo_scale(cr, sx, sy);
    gdk_cairo_set_source_pixbuf(cr, pix, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    if (dcfg.mode == WP_TILE)
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT);
    cairo_paint(cr);
    cairo_restore(cr);
}

static void pixmap_free(void *u) {
    Pixmap *pm = u;
    XFreePixmap(GDK_DISPLAY_XDISPLAY(gdk_display_get_default()), *pm);
    g_free(pm);
}

/* An image surface turned into an X pixmap with a plain XPutImage: the
 * pixels live in the X server, not in this long-lived process (8 MiB per
 * 1920x1080 monitor). Not through cairo: its xlib backend uploads big
 * images through a shared memory pool that it keeps. */
static cairo_surface_t *to_pixmap(GtkWidget *da, cairo_surface_t *img, int W, int H) {
    GdkWindow *gw = gtk_widget_get_window(da);
    if (!GDK_IS_X11_WINDOW(gw))
        return img;
    Display *dpy = GDK_WINDOW_XDISPLAY(gw);
    Visual *vis = GDK_VISUAL_XVISUAL(gdk_window_get_visual(gw));
    int depth = gdk_visual_get_depth(gdk_window_get_visual(gw));
    if (depth != 24 && depth != 32)
        return img;
    cairo_surface_flush(img);
    XImage *xi = XCreateImage(dpy, vis, depth, ZPixmap, 0,
                              (char *)cairo_image_surface_get_data(img), W, H, 32,
                              cairo_image_surface_get_stride(img));
    if (!xi)
        return img;
    Pixmap *pm = g_new(Pixmap, 1);
    *pm = XCreatePixmap(dpy, GDK_WINDOW_XID(gw), W, H, depth);
    GC gc = XCreateGC(dpy, *pm, 0, NULL);
    XPutImage(dpy, *pm, gc, xi, 0, 0, 0, 0, W, H);   /* Xlib splits it */
    XFreeGC(dpy, gc);
    xi->data = NULL;                                 /* cairo's pixels */
    XDestroyImage(xi);
    cairo_surface_destroy(img);
    cairo_surface_t *s = cairo_xlib_surface_create(dpy, *pm, vis, W, H);
    static cairo_user_data_key_t key;
    cairo_surface_set_user_data(s, &key, pm, pixmap_free);
    return s;
}

/* Wallpaper of one desktop window, rendered once per size. */
static cairo_surface_t *bg_surface(GtkWidget *da) {
    int W = gtk_widget_get_allocated_width(da), H = gtk_widget_get_allocated_height(da);
    cairo_surface_t *s = g_object_get_data(G_OBJECT(da), "cocon-bg");
    int size = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "cocon-bg-size"));
    if (s && size == W * 65536 + H)
        return s;
    GdkPixbuf *pix = wp_load();
    s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    cairo_t *cr = cairo_create(s);
    wp_render(cr, pix, W, H);
    cairo_destroy(cr);
    if (pix)
        g_object_unref(pix);
    s = to_pixmap(da, s, W, H);
    g_object_set_data(G_OBJECT(da), "cocon-bg-size", GINT_TO_POINTER(W * 65536 + H));
    g_object_set_data_full(G_OBJECT(da), "cocon-bg", s, (GDestroyNotify)cairo_surface_destroy);
    return s;
}

/* Root pixmap for pseudo-transparent panels (lxpanel): Esetroot way, on
 * a connection kept after close; the previous one we made is freed. */
static void root_set(void) {
    GdkDisplay *gd = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(gd))
        return;
    Display *dpy = XOpenDisplay(DisplayString(GDK_DISPLAY_XDISPLAY(gd)));
    if (!dpy)
        return;
    int sn = DefaultScreen(dpy), W = DisplayWidth(dpy, sn), H = DisplayHeight(dpy, sn);
    Window root = RootWindow(dpy, sn);
    Atom a_root = XInternAtom(dpy, "_XROOTPMAP_ID", False);
    Atom a_eset = XInternAtom(dpy, "ESETROOT_PMAP_ID", False);
    Atom a_own = XInternAtom(dpy, "_COCON_ROOTPMAP", False);
    Pixmap pm = XCreatePixmap(dpy, root, W, H, DefaultDepth(dpy, sn));
    cairo_surface_t *s = cairo_xlib_surface_create(dpy, pm, DefaultVisual(dpy, sn), W, H);
    cairo_t *cr = cairo_create(s);
    GdkPixbuf *pix = wp_load();
    for (int i = 0; i < gdk_display_get_n_monitors(gd); i++) {
        GdkRectangle g;
        gdk_monitor_get_geometry(gdk_display_get_monitor(gd, i), &g);
        cairo_save(cr);
        cairo_rectangle(cr, g.x, g.y, g.width, g.height);
        cairo_clip(cr);
        cairo_translate(cr, g.x, g.y);
        wp_render(cr, pix, g.width, g.height);
        cairo_restore(cr);
    }
    if (pix)
        g_object_unref(pix);
    cairo_destroy(cr);
    cairo_surface_destroy(s);

    Atom type;
    int fmt;
    unsigned long n, after;
    unsigned char *own = NULL, *eset = NULL;
    XGetWindowProperty(dpy, root, a_own, 0, 1, False, XA_PIXMAP, &type, &fmt, &n, &after, &own);
    XGetWindowProperty(dpy, root, a_eset, 0, 1, False, XA_PIXMAP, &type, &fmt, &n, &after, &eset);
    if (own && eset && *(Pixmap *)own == *(Pixmap *)eset)
        XKillClient(dpy, *(Pixmap *)own);
    if (own)
        XFree(own);
    if (eset)
        XFree(eset);
    XChangeProperty(dpy, root, a_root, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&pm, 1);
    XChangeProperty(dpy, root, a_eset, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&pm, 1);
    XChangeProperty(dpy, root, a_own, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&pm, 1);
    XSetWindowBackgroundPixmap(dpy, root, pm);
    XClearWindow(dpy, root);
    XSetCloseDownMode(dpy, RetainPermanent);
    XCloseDisplay(dpy);
}

static GList *desk_areas(void) {
    GList *l = NULL;
    for (GList *i = desk_bgs; i; i = i->next)
        l = g_list_prepend(l, gtk_bin_get_child(GTK_BIN(i->data)));
    if (desk)
        l = g_list_prepend(l, desk->desk);
    return l;
}

static void desk_bg_changed(void) {
    GList *l = desk_areas();
    for (GList *i = l; i; i = i->next) {
        g_object_set_data(G_OBJECT(i->data), "cocon-bg", NULL);
        gtk_widget_queue_draw(i->data);
    }
    g_list_free(l);
    root_set();
}

/* [files] edited by hand while we run: take it, or the next window
 * close would write the old values back over it. */
static void cfg_reload(void) {
    GKeyFile *kf = g_key_file_new();
    char *p = cfg_path(), *now;
    g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL);
    now = files_dump(kf);
    gboolean same = g_strcmp0(now, files_seen) == 0;
    g_key_file_free(kf);
    g_free(now);
    g_free(p);
    if (same)
        return;
    int size = cfg.icon_size;
    cfg_load();
    if (dbg())
        g_printerr("cocon-files: files.conf changed, icon size %d\n", cfg.icon_size);
    set_hidden(cfg.show_hidden);
    set_menubar(cfg.show_menubar);
    set_sort(cfg.sort, cfg.sort_desc);
    if (cfg.icon_size != size)
        for (GList *l = wins; l; l = l->next)
            apply_zoom(l->data);
}

/* files.conf rewritten by another program (cocon-ctrl dark mode sets
 * [desktop] wallpaper=, or by hand): reload, redraw the desktop only if
 * the background moved. */
static void cfg_changed(GFileMonitor *m, GFile *f, GFile *other,
                        GFileMonitorEvent ev, gpointer u) {
    (void)m;
    (void)f;
    (void)other;
    (void)u;
    if (ev != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT
        && ev != G_FILE_MONITOR_EVENT_CREATED)
        return;
    cfg_reload();
    if (!desk)
        return;
    char *wall = g_strdup(dcfg.wallpaper);
    int mode = dcfg.mode;
    GdkRGBA color = dcfg.color;
    desk_cfg_load();
    if (g_strcmp0(wall, dcfg.wallpaper) || mode != dcfg.mode
        || !gdk_rgba_equal(&color, &dcfg.color))
        desk_bg_changed();
    g_free(wall);
}

/* Cell grid inside the primary monitor work area, filled by columns. */
static void desk_relayout(Win *w) {
    GdkMonitor *mon = g_object_get_data(G_OBJECT(w->window), "cocon-mon");
    if (!mon)
        return;
    GdkRectangle g, wa;
    gdk_monitor_get_geometry(mon, &g);
    gdk_monitor_get_workarea(mon, &wa);
    PangoLayout *l = gtk_widget_create_pango_layout(w->desk, "Ag");
    int lh;
    pango_layout_get_pixel_size(l, NULL, &lh);
    g_object_unref(l);
    w->dk_ch = DESK_PAD + DESK_ICON + 4 + 2 * lh + DESK_PAD + 4;
    w->dk_ox = wa.x - g.x + DESK_MARGIN;
    w->dk_oy = wa.y - g.y + DESK_MARGIN;
    w->dk_rows = MAX(1, (wa.height - 2 * DESK_MARGIN) / w->dk_ch);
    if (dbg())
        g_printerr("cocon-files: desktop grid at %d,%d, %d rows of %d px\n",
                   w->dk_ox, w->dk_oy, w->dk_rows, w->dk_ch);
    gtk_widget_queue_draw(w->desk);
}

static void desk_cell_rect(Win *w, int i, GdkRectangle *r) {
    r->x = w->dk_ox + (i / w->dk_rows) * DESK_CELL_W;
    r->y = w->dk_oy + (i % w->dk_rows) * w->dk_ch;
    r->width = DESK_CELL_W - 4;
    r->height = w->dk_ch - 4;
}

static int desk_index_at(Win *w, double x, double y) {
    x -= w->dk_ox;
    y -= w->dk_oy;
    if (x < 0 || y < 0 || !w->filter)
        return -1;
    int c = x / DESK_CELL_W, r = y / w->dk_ch;
    int i = c * w->dk_rows + r;
    if (r >= w->dk_rows || i >= gtk_tree_model_iter_n_children(w->filter, NULL))
        return -1;
    GdkRectangle rc;
    desk_cell_rect(w, i, &rc);
    return x + w->dk_ox < rc.x + rc.width && y + w->dk_oy < rc.y + rc.height ? i : -1;
}

static void desk_sel_changed(Win *w) {
    gtk_widget_queue_draw(w->desk);
    status_later(w);
}

static void desk_hover(Win *w, int i) {
    if (i != w->dk_hover) {
        w->dk_hover = i;
        gtk_widget_queue_draw(w->desk);
    }
}

static gboolean desk_leave(GtkWidget *da, GdkEvent *ev, Win *w) {
    (void)da;
    (void)ev;
    desk_hover(w, -1);
    return FALSE;
}

static void desk_rubber(Win *w) {
    GdkRectangle rb = { (int)MIN(w->rx0, w->rx1), (int)MIN(w->ry0, w->ry1),
                        (int)fabs(w->rx1 - w->rx0) + 1, (int)fabs(w->ry1 - w->ry0) + 1 };
    GtkTreeIter it;
    int i = 0;
    g_hash_table_remove_all(w->dk_sel);
    gboolean ok = w->filter && gtk_tree_model_get_iter_first(w->filter, &it);
    for (; ok; ok = gtk_tree_model_iter_next(w->filter, &it), i++) {
        GdkRectangle r;
        desk_cell_rect(w, i, &r);
        if (gdk_rectangle_intersect(&r, &rb, NULL))
            g_hash_table_add(w->dk_sel, row_name(w->filter, &it));
    }
    desk_sel_changed(w);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static PangoLayout *desk_layout(GtkWidget *da) {
    PangoLayout *l = gtk_widget_create_pango_layout(da, NULL);
    pango_layout_set_width(l, (DESK_CELL_W - 12) * PANGO_SCALE);
    pango_layout_set_height(l, -2);
    pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    return l;
}

static gboolean desk_draw(GtkWidget *da, cairo_t *cr, gpointer data) {
    (void)data;
    cairo_set_source_surface(cr, bg_surface(da), 0, 0);
    cairo_paint(cr);
    Win *w = desk;
    if (!w || da != w->desk || !w->filter)
        return TRUE;
    GdkRGBA sel;
    if (!gtk_style_context_lookup_color(gtk_widget_get_style_context(da),
                                        "selected_bg_color", &sel))
        gdk_rgba_parse(&sel, "#f09609");
    gboolean focus = gtk_widget_has_focus(da);
    PangoLayout *l = desk_layout(da);
    GdkRectangle clip;
    gdk_cairo_get_clip_rectangle(cr, &clip);
    GtkTreeIter it;
    int i = 0;
    gboolean ok = gtk_tree_model_get_iter_first(w->filter, &it);
    for (; ok; ok = gtk_tree_model_iter_next(w->filter, &it), i++) {
        GdkRectangle r;
        desk_cell_rect(w, i, &r);
        if (!gdk_rectangle_intersect(&r, &clip, NULL))
            continue;
        GdkPixbuf *pix;
        char *name;
        gtk_tree_model_get(w->filter, &it, COL_ICON, &pix, COL_NAME, &name, -1);
        gboolean s = desk_iter_selected(w, &it);
        if (s || i == w->dk_drop || i == w->dk_hover) {
            rounded(cr, r.x, r.y, r.width, r.height, 6);
            if (s)
                cairo_set_source_rgba(cr, sel.red, sel.green, sel.blue, focus ? 0.75 : 0.5);
            else
                cairo_set_source_rgba(cr, 1, 1, 1, i == w->dk_drop ? 0.3 : 0.12);
            cairo_fill(cr);
        }
        if (pix) {
            int pw = gdk_pixbuf_get_width(pix), ph = gdk_pixbuf_get_height(pix);
            gdk_cairo_set_source_pixbuf(cr, pix, r.x + (r.width - pw) / 2,
                                        r.y + DESK_PAD + (DESK_ICON - ph) / 2);
            cairo_paint(cr);
            g_object_unref(pix);
        }
        pango_layout_set_text(l, name ? name : "", -1);
        double tx = r.x + 6, ty = r.y + DESK_PAD + DESK_ICON + 4;
        cairo_move_to(cr, tx + 1, ty + 1);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.8);
        pango_cairo_show_layout(cr, l);
        cairo_move_to(cr, tx, ty);
        cairo_set_source_rgb(cr, 1, 1, 1);
        pango_cairo_show_layout(cr, l);
        g_free(name);
    }
    g_object_unref(l);
    if (w->dk_rubber) {
        double x = MIN(w->rx0, w->rx1) + 0.5, y = MIN(w->ry0, w->ry1) + 0.5;
        cairo_rectangle(cr, x, y, fabs(w->rx1 - w->rx0), fabs(w->ry1 - w->ry0));
        cairo_set_source_rgba(cr, sel.red, sel.green, sel.blue, 0.25);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, sel.red, sel.green, sel.blue, 0.9);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
    }
    return TRUE;
}

/* Full name when the two lines cut it. */
static gboolean desk_tooltip(GtkWidget *da, int x, int y, gboolean kb, GtkTooltip *tip, Win *w) {
    (void)kb;
    int i = desk_index_at(w, x, y);
    GtkTreeIter it;
    if (i < 0 || !gtk_tree_model_iter_nth_child(w->filter, &it, NULL, i))
        return FALSE;
    char *name;
    gtk_tree_model_get(w->filter, &it, COL_NAME, &name, -1);
    PangoLayout *l = desk_layout(da);
    pango_layout_set_text(l, name, -1);
    gboolean show = pango_layout_is_ellipsized(l);
    if (show) {
        GdkRectangle r;
        desk_cell_rect(w, i, &r);
        gtk_tooltip_set_text(tip, name);
        gtk_tooltip_set_tip_area(tip, &r);
    }
    g_object_unref(l);
    g_free(name);
    return show;
}

static void desk_move(Win *w, guint key, gboolean extend) {
    int n = w->filter ? gtk_tree_model_iter_n_children(w->filter, NULL) : 0;
    if (!n)
        return;
    int c = w->dk_cursor, d = key == GDK_KEY_Up ? -1 : key == GDK_KEY_Down ? 1
                               : key == GDK_KEY_Left ? -w->dk_rows : w->dk_rows;
    c = c < 0 || c >= n ? 0 : CLAMP(c + d, 0, n - 1);
    if (extend && w->anchor >= 0) {
        select_range(w, w->anchor, c);
        w->dk_cursor = c;
    } else {
        GtkTreePath *p = gtk_tree_path_new_from_indices(c, -1);
        select_only(w, p);
        gtk_tree_path_free(p);
    }
}

static gboolean desk_key(GtkWidget *win, GdkEventKey *ev, Win *w) {
    guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
    guint k = gdk_keyval_to_lower(ev->keyval);
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(win));
    if (focus && GTK_IS_EDITABLE(focus))
        return FALSE;
    if (mods == GDK_CONTROL_MASK) {
        switch (k) {
        case GDK_KEY_a: sel_all(w); return TRUE;
        case GDK_KEY_c: clip_set(w, FALSE); return TRUE;
        case GDK_KEY_x: clip_set(w, TRUE); return TRUE;
        case GDK_KEY_v: paste_into(w, w->dir); return TRUE;
        case GDK_KEY_r: load_dir(w); return TRUE;
        }
    }
    if (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && k == GDK_KEY_n) {
        act_new_folder(w);
        return TRUE;
    }
    if (mods == GDK_MOD1_MASK && (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) {
        act_props(w);
        return TRUE;
    }
    if (mods != 0 && mods != GDK_SHIFT_MASK)
        return FALSE;
    switch (ev->keyval) {
    case GDK_KEY_Delete: case GDK_KEY_KP_Delete:
        mods ? act_delete(w) : act_trash(w);
        return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_ISO_Enter:
        activate_selection(w, FALSE);
        return TRUE;
    case GDK_KEY_F2: act_rename(w); return TRUE;
    case GDK_KEY_F4: open_terminal(w); return TRUE;
    case GDK_KEY_F5: load_dir(w); return TRUE;
    case GDK_KEY_Escape: sel_none(w); return TRUE;
    case GDK_KEY_Up: case GDK_KEY_Down: case GDK_KEY_Left: case GDK_KEY_Right:
        desk_move(w, ev->keyval, mods == GDK_SHIFT_MASK);
        return TRUE;
    case GDK_KEY_Menu: case GDK_KEY_F10:
        if (ev->keyval == GDK_KEY_F10 && !mods)
            return FALSE;
        {
            GList *s = sel_paths(w);
            s ? item_menu(w, (GdkEvent *)ev) : bg_menu(w, (GdkEvent *)ev);
            paths_free(s);
        }
        return TRUE;
    }
    return FALSE;
}

/* One undecorated desktop-type window covering a monitor. */
static GtkWidget *desk_window(GdkMonitor *mon) {
    GtkWidget *win = gtk_application_window_new(app), *da = gtk_drawing_area_new();
    GdkRectangle g;
    gdk_monitor_get_geometry(mon, &g);
    gtk_widget_set_name(win, "cocon-desktop");
    gtk_window_set_title(GTK_WINDOW(win), _("Desktop"));
    gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_DESKTOP);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
    gtk_window_stick(GTK_WINDOW(win));
    gtk_window_move(GTK_WINDOW(win), g.x, g.y);
    gtk_window_set_default_size(GTK_WINDOW(win), g.width, g.height);
    gtk_window_resize(GTK_WINDOW(win), g.width, g.height);
    g_object_set_data(G_OBJECT(win), "cocon-mon", mon);
    g_signal_connect(da, "draw", G_CALLBACK(desk_draw), NULL);
    gtk_container_add(GTK_CONTAINER(win), da);
    return win;
}

static GdkMonitor *primary_monitor(void) {
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    return m ? m : gdk_display_get_monitor(d, 0);
}

/* Monitors changed: the icons follow the primary monitor, the other
 * monitors get fresh wallpaper windows. */
static void desk_monitors(void) {
    g_list_free_full(desk_bgs, (GDestroyNotify)gtk_widget_destroy);
    desk_bgs = NULL;
    if (!desk)
        return;
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *pm = primary_monitor();
    GdkRectangle g;
    gdk_monitor_get_geometry(pm, &g);
    g_object_set_data(G_OBJECT(desk->window), "cocon-mon", pm);
    gtk_window_move(GTK_WINDOW(desk->window), g.x, g.y);
    gtk_window_resize(GTK_WINDOW(desk->window), g.width, g.height);
    for (int i = 0; i < gdk_display_get_n_monitors(d); i++) {
        GdkMonitor *m = gdk_display_get_monitor(d, i);
        if (m != pm) {
            GtkWidget *win = desk_window(m);
            desk_bgs = g_list_prepend(desk_bgs, win);
            gtk_widget_show_all(win);
        }
    }
    desk_relayout(desk);
    root_set();
}

static void desk_screen_changed(GdkScreen *s) {
    (void)s;
    desk_monitors();
}

/* _NET_WORKAREA changes when a panel or dock reserves space. */
static GdkFilterReturn root_filter(GdkXEvent *xev, GdkEvent *ev, gpointer data) {
    XEvent *x = xev;
    (void)ev;
    (void)data;
    if (desk && x->type == PropertyNotify
        && x->xproperty.atom == gdk_x11_get_xatom_by_name("_NET_WORKAREA"))
        desk_relayout(desk);
    return GDK_FILTER_CONTINUE;
}

static void desk_start(void) {
    if (desk)
        return;
    const char *dd = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
    char *path = dd && strcmp(dd, g_get_home_dir()) != 0 ? g_strdup(dd)
               : g_build_filename(g_get_home_dir(), "Desktop", NULL);
    g_mkdir_with_parents(path, 0755);
    desk_cfg_load();

    Win *w = g_new0(Win, 1);
    w->id = ++win_seq;
    w->desktop = TRUE;
    w->anchor = w->dk_cursor = w->dk_drop = w->dk_hover = -1;
    w->rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    w->dk_sel = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    w->window = desk_window(primary_monitor());
    w->desk = gtk_bin_get_child(GTK_BIN(w->window));
    gtk_widget_set_can_focus(w->desk, TRUE);
    gtk_widget_set_has_tooltip(w->desk, TRUE);
    gtk_widget_add_events(w->desk, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(w->desk, "query-tooltip", G_CALLBACK(desk_tooltip), w);
    g_signal_connect(w->desk, "leave-notify-event", G_CALLBACK(desk_leave), w);
    g_signal_connect_swapped(w->desk, "focus-in-event", G_CALLBACK(gtk_widget_queue_draw), w->desk);
    g_signal_connect_swapped(w->desk, "focus-out-event", G_CALLBACK(gtk_widget_queue_draw), w->desk);
    view_signals(w, w->desk);
    g_signal_connect(w->window, "key-press-event", G_CALLBACK(on_key), w);
    g_signal_connect(w->window, "delete-event", G_CALLBACK(win_delete), w);
    g_signal_connect(w->window, "destroy", G_CALLBACK(win_destroy), w);
    wins = g_list_append(wins, w);
    desk = w;

    GdkScreen *scr = gdk_screen_get_default();
    g_signal_connect(scr, "monitors-changed", G_CALLBACK(desk_screen_changed), NULL);
    g_signal_connect(scr, "size-changed", G_CALLBACK(desk_screen_changed), NULL);
    GdkWindow *root = gdk_get_default_root_window();
    gdk_window_set_events(root, gdk_window_get_events(root) | GDK_PROPERTY_CHANGE_MASK);
    gdk_window_add_filter(root, root_filter, NULL);

    gtk_widget_show_all(w->window);
    desk_monitors();
    w->dir = g_file_new_for_path(path);
    if (dbg())
        g_printerr("cocon-files: desktop %s, rows %d\n", path, w->dk_rows);
    load_dir(w);
    gtk_widget_grab_focus(w->desk);
    g_free(path);
}

/* ---------- desktop background ---------- */

/* Set in cocon-prefs, Appearance (one wallpaper per light/dark mode, the
 * slots cocon-ctrl swaps): no second editor here. The desktop follows
 * files.conf live (desk_cfg_changed). */
static void act_background(Win *w) {
    char *argv[] = { "cocon-prefs", "appearance", NULL };
    GError *e = NULL;
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
        error_dialog(GTK_WINDOW(w->window), _("Could not open the preferences"), e->message);
        g_error_free(e);
    }
}

/* ---------- application ---------- */

static const char *css =
    "#cocon-files .cocon-status { padding: 3px 10px; border-radius: 6px 0 0 0;"
    "  border-top: 1px solid alpha(currentColor, 0.15);"
    "  border-left: 1px solid alpha(currentColor, 0.15); }"
    "#cocon-files .cocon-empty { font-size: 15px; opacity: 0.55; }"
    /* sidebar edge: one solid bar as in Pli and TazTerm, no grip dots,
     * no theme margins, no border */
    "#cocon-files paned > separator { min-width: 4px; margin: 0;"
    "  border: none; background-image: none; -gtk-icon-source: none;"
    "  background-color: alpha(currentColor, 0.05); }"
    "#cocon-files placessidebar, #cocon-files placessidebar > * { border: none; }"
    /* its section lines run up to the bar */
    "#cocon-files placessidebar separator { margin-left: 0; margin-right: 0; }"
    /* unmounted USB drives under the sidebar, rows as its own */
    "#cocon-files .cocon-usb { background: transparent; }"
    "#cocon-files .cocon-bm-sep { margin: 7px 0 3px 0; }"
    /* the two sidebars and the drives in one column: no list padding */
    "#cocon-files .cocon-side placessidebar list { padding: 0; margin: 0; }"
    /* GTK keeps its New bookmark row folded, not hidden: 8 px of
     * padding above the bookmarks (the drop feedback still unfolds it) */
    "#cocon-files placessidebar row.sidebar-new-bookmark-row { padding-top: 0;"
    "  padding-bottom: 0; }"
    "#cocon-files .cocon-usb row { padding: 0 10px; min-height: 28px; }"
    "#cocon-files .cocon-usb image { margin-right: 7px; }"
    "#cocon-files .cocon-usb button { padding: 2px 4px; min-height: 0; }"
    "#cocon-files .cocon-usb button image { margin: 0; }"
    "#cocon-files .cocon-pathbar button.current { font-weight: bold; }"
    "#cocon-files .cocon-pathbar button { padding-left: 8px; padding-right: 8px; }"
    "#cocon-files .cocon-search image.left { margin-right: 6px; }"
    "#cocon-files .cocon-root { padding: 4px; font-weight: bold;"
    "  background: #c01c28; color: #ffffff; }"
    "#cocon-files .cocon-trash { padding: 6px 10px;"
    "  border-bottom: 1px solid alpha(currentColor, 0.15); }"
    "#cocon-files .cocon-ops { padding: 6px 10px;"
    "  border-top: 1px solid alpha(currentColor, 0.15); }"
    /* drop target folder in the list (GTK frames the row, most themes
     * leave that frame invisible; the grid has its own highlight) */
    "#cocon-files treeview.view:drop(active) { border: 2px solid #f09609;"
    "  border-radius: 4px; }";

static void a_desktop(GSimpleAction *a, GVariant *v, gpointer d) {
    (void)a;
    (void)v;
    (void)d;
    desk_start();
}

static void app_startup(GApplication *a) {
    (void)a;
    g_unsetenv("GDK_GL");   /* read by gtk_init, not for launched apps */
    cfg_load();
    char *cp = cfg_path();
    GFile *cf = g_file_new_for_path(cp);
    GFileMonitor *cm = g_file_monitor_file(cf, G_FILE_MONITOR_NONE, NULL, NULL);
    if (cm)  /* lives as long as the instance */
        g_signal_connect(cm, "changed", G_CALLBACK(cfg_changed), NULL);
    g_object_unref(cf);
    g_free(cp);
    icon_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
    desc_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    thumb_types = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GSList *fmts = gdk_pixbuf_get_formats();
    for (GSList *l = fmts; l; l = l->next) {
        char **m = gdk_pixbuf_format_get_mime_types(l->data);
        for (int i = 0; m && m[i]; i++)
            g_hash_table_add(thumb_types, g_strdup(m[i]));
        g_strfreev(m);
    }
    g_slist_free(fmts);
    thumb_pool = g_thread_pool_new(thumb_work, NULL, 2, FALSE, NULL);
    usb_init();
    atom_gnome = gdk_atom_intern_static_string("x-special/gnome-copied-files");
    drag_targets = gtk_target_list_new(NULL, 0);
    gtk_target_list_add_uri_targets(drag_targets, 0);
    gtk_target_list_add_text_targets(drag_targets, 1);
    g_signal_connect(gtk_icon_theme_get_default(), "changed",
                     G_CALLBACK(icon_theme_changed), NULL);
    static const GActionEntry app_actions[] = {
        { "desktop", a_desktop, NULL, NULL, NULL, { 0 } },
    };
    g_action_map_add_action_entries(G_ACTION_MAP(app), app_actions,
                                    G_N_ELEMENTS(app_actions), NULL);
    GtkCssProvider *p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(p);
}

static void app_activate(GApplication *a) {
    (void)a;
    if (desktop_mode) {
        desktop_mode = FALSE;
        desk_start();
    } else {
        win_new(NULL);
    }
}

/* --desktop: start it here, or ask the running instance to. */
static int app_local_options(GApplication *a, GVariantDict *opts) {
    GError *e = NULL;
    if (!g_variant_dict_contains(opts, "desktop"))
        return -1;
    if (!g_application_register(a, NULL, &e)) {
        g_printerr("cocon-files: %s\n", e->message);
        g_error_free(e);
        return 1;
    }
    if (!g_application_get_is_remote(a)) {
        desktop_mode = TRUE;
        return -1;
    }
    g_action_group_activate_action(G_ACTION_GROUP(a), "desktop", NULL);
    GDBusConnection *c = g_application_get_dbus_connection(a);
    if (c)
        g_dbus_connection_flush_sync(c, NULL, NULL);
    return 0;
}

static void app_open(GApplication *a, GFile **files, int n, const char *hint) {
    (void)a;
    (void)hint;
    for (int i = 0; i < n; i++)
        win_new(files[i]);
}

int main(int argc, char **argv) {
    /* Large buffers (wallpaper surfaces, thumbnails, pixbufs) always in
     * their own mmap, given back on free. glibc's dynamic threshold would
     * move them into the heap after the first free, and the heap of this
     * long-lived process never shrinks: 18 -> 13 MiB at start, 22 -> 13
     * after wallpaper changes (desktop, 1920x1080). */
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    /* GTK 3 loads libGL and the Mesa driver when it opens the display,
     * only to pick visuals: about 2.5 MiB per process, and we never draw
     * with GL. Dropped again at startup, so launched apps keep GL. */
    g_setenv("GDK_GL", "disable", TRUE);
    g_set_application_name("Cocon Files");
    /* root never joins the user's instance on the session bus */
    as_root = geteuid() == 0;
    app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_OPEN
                              | (as_root ? G_APPLICATION_NON_UNIQUE : 0));
    g_signal_connect(app, "startup", G_CALLBACK(app_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(app_open), NULL);
    g_signal_connect(app, "handle-local-options", G_CALLBACK(app_local_options), NULL);
    g_application_add_main_option(G_APPLICATION(app), "desktop", 0, 0, G_OPTION_ARG_NONE,
                                  _("Show the desktop icons and the wallpaper"), NULL);
    int r = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return r;
}
