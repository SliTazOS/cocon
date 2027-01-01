/* cocon-panel — top or bottom panel of the Cocon desktop (SliTaz + Openbox).
 *
 * - Three fixed zones in a GtkBox with a center widget: the clock stays at
 *   the exact screen center whatever the width of the sides, or goes to
 *   the right end (right=true in [clock]).
 * - Start: SliTaz button (cocon-dash), desktop dots, window list of the
 *   current desktop (EWMH over Xlib, driven by PropertyNotify, no polling).
 * - Center (or right): clock, click opens the calendar popup with the notification
 *   history and Do Not Disturb.
 * - End: tray (XEmbed + StatusNotifierItem with dbusmenu), status block (network, Bluetooth, sound, battery,
 *   click opens cocon-ctrl).
 * - Notification server (org.freedesktop.Notifications 1.2).
 * - One panel per monitor, DOCK window with _NET_WM_STRUT_PARTIAL so
 *   maximized windows stop under it.
 * - Config: ~/.config/cocon/panel.conf, else /etc/xdg/cocon/panel.conf,
 *   reloaded live.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, glib, X11, alsa-lib.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <cairo-xlib.h>
#include <gtk/gtkx.h>
#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <malloc.h>
#include <langinfo.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <math.h>
#include <poll.h>
#include <net/if.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <glib-unix.h>
#include <alsa/asoundlib.h>
#include <signal.h>
#include <sys/prctl.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-panel"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID "org.slitaz.cocon.panel"
#define MAX_PANELS 8
#define ICON_PX 18
#define TRAY_ICON_DEFAULT ICON_PX
#define TRAY_ICON_MIN 16
#define HEIGHT_MIN 24
#define HEIGHT_MAX 48
#define HEIGHT_DEFAULT 30
#define TITLE_CHARS 16      /* window button: max title width, shrinks below */
#define POLL_S 2            /* network, battery, bluetooth refresh */
#define VOL_STEP 5          /* percent per scroll step */
#define EDGE_PX 8           /* gap between the screen edges and the side zones */
#define SYS_CONF "/etc/xdg/cocon/panel.conf"
#define PKGS_UP "/var/lib/tazpkg/packages.up"

#define DBG(...) do { if (g_debug) g_printerr("cocon-panel: " __VA_ARGS__); } while (0)

/* ---------- state ---------- */

typedef struct {
    int       height;
    int       opacity;       /* background opacity, 0-100 (100 = opaque) */
    gboolean  bottom;        /* panel at the bottom of the screen */
    gboolean  date;          /* short date before the time */
    gboolean  seconds;
    char     *format;        /* strftime override, NULL = locale */
    gboolean  weeks;         /* week numbers in the calendar */
    gboolean  clock_right;   /* clock at the right end, else centered */
    gboolean  titles;        /* window titles, else icons only */
    gboolean  all_desktops;  /* list windows of every desktop */
    gboolean  notify_enabled; /* own org.freedesktop.Notifications */
    int       notify_timeout; /* seconds, popups without their own */
    int       tray_icon_px;   /* [tray] icon-size, independent of ICON_PX */
} Config;

typedef struct {
    GtkWidget   *win;
    GdkRectangle geo;
    cairo_pattern_t *bg_pat; /* blended wallpaper/theme background */
    cairo_surface_t *bg_surf;
    GtkWidget   *desks;      /* desktop dots */
    GtkWidget   *tasks;      /* window buttons */
    GtkWidget   *clock;      /* clock button */
    GtkWidget   *clock_lbl;
    GtkWidget   *dnd_img, *dot;   /* clock marks: Do Not Disturb, unseen */
    GtkWidget   *tray;       /* tray icons (primary monitor only) */
    GtkWidget   *upd_btn;    /* update dot: opens spk-gui */
    GtkWidget   *st_btn;     /* status block: opens cocon-ctrl */
    GtkWidget   *net_img, *bt_img, *vol_img, *bat_img, *bat_lbl;
} Panel;

typedef struct {
    Window       xid;
    char        *title;
    GdkPixbuf   *icon;
    unsigned long desktop;   /* 0xFFFFFFFF = all desktops */
    gboolean     listed;     /* normal window, not skip-taskbar */
    gboolean     hidden;     /* minimized */
    gboolean     urgent;
    GtkWidget   *btn[MAX_PANELS];
    GtkWidget   *img[MAX_PANELS];
    GtkWidget   *lbl[MAX_PANELS];
} Task;

static GtkApplication *g_app;
static gboolean        g_debug;
static gboolean        g_composited; /* a compositor owns the screen */
static Config          g_cfg;
static Panel           g_panels[MAX_PANELS];
static int             g_npanels;
static int             g_last_screen_w = -1;
static int             g_last_screen_h = -1;
static int             g_last_monitors = -1;
static GList          *g_tasks;          /* Task*, _NET_CLIENT_LIST order */
static Window          g_active;
static unsigned long   g_cur_desk, g_ndesks = 1;
static guint           g_sync_id, g_rebuild_id, g_clock_id;
static GtkCssProvider *g_theme_css;
static GdkRGBA         g_accent = { 0.91, 0.46, 0.17, 1.0 };  /* theme selected_bg */
static GdkRGBA         g_fgc = { 0.93, 0.93, 0.93, 1.0 };     /* theme fg */
static GdkRGBA         g_bgc = { 0.08, 0.09, 0.10, 1.0 };     /* theme bg */
static GFileMonitor   *g_conf_mon[2];
static GFileMonitor   *g_upd_mon;
static int             g_upd_count;

static Display *g_xdpy;
static Window   g_root;
static Atom A_CLIENT_LIST, A_ACTIVE, A_CUR_DESK, A_NUM_DESKS, A_WM_NAME,
            A_WM_ICON, A_WM_STATE, A_WM_DESKTOP, A_UTF8, A_ROOTPMAP, A_ESETROOT;

/* ---------- config ---------- */

static gboolean kf_bool(GKeyFile *kf, const char *g, const char *k, gboolean def) {
    GError *e = NULL;
    gboolean v = g_key_file_get_boolean(kf, g, k, &e);
    if (e) { g_error_free(e); return def; }
    return v;
}

static int kf_int(GKeyFile *kf, const char *g, const char *k, int def) {
    GError *e = NULL;
    int v = g_key_file_get_integer(kf, g, k, &e);
    if (e) { g_error_free(e); return def; }
    return v;
}

static char *user_conf(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "panel.conf", NULL);
}

/* [tray] icon-size: 18px, 24, or 80% of the panel height. Percentages and
 * pixels are clamped to 16..height-6; invalid values keep the old 18px look. */
static int tray_icon_parse(const char *value, int height) {
    int max = MAX(TRAY_ICON_MIN, height - 6);
    char *end;
    double n = value ? g_ascii_strtod(value, &end) : 0;

    if (!value || end == value || !isfinite(n))
        n = TRAY_ICON_DEFAULT;
    else if (!strcmp(end, "%"))
        n = height * n / 100.0;
    else if (*end && strcmp(end, "px"))
        n = TRAY_ICON_DEFAULT;
    if (n <= 0) n = TRAY_ICON_DEFAULT;
    return CLAMP((int)(n + 0.5), TRAY_ICON_MIN, max);
}

static void config_load(void) {
    GKeyFile *kf = g_key_file_new();
    char *path = user_conf();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
        g_key_file_load_from_file(kf, SYS_CONF, G_KEY_FILE_NONE, NULL);
    g_free(path);

    g_cfg.height = CLAMP(kf_int(kf, "panel", "height", HEIGHT_DEFAULT),
                         HEIGHT_MIN, HEIGHT_MAX);
    char *tray_size = g_key_file_get_string(kf, "tray", "icon-size", NULL);
    g_cfg.tray_icon_px = tray_icon_parse(tray_size, g_cfg.height);
    g_free(tray_size);
    g_cfg.opacity = CLAMP(kf_int(kf, "panel", "opacity", 100), 0, 100);
    g_cfg.bottom = kf_bool(kf, "panel", "bottom", FALSE);
    g_cfg.date = kf_bool(kf, "clock", "date", TRUE);
    g_cfg.seconds = kf_bool(kf, "clock", "seconds", FALSE);
    g_cfg.weeks = kf_bool(kf, "clock", "weeks", FALSE);
    g_cfg.clock_right = kf_bool(kf, "clock", "right", FALSE);
    g_free(g_cfg.format);
    g_cfg.format = g_key_file_get_string(kf, "clock", "format", NULL);
    if (g_cfg.format) {
        g_strstrip(g_cfg.format);
        if (!*g_cfg.format) { g_free(g_cfg.format); g_cfg.format = NULL; }
    }
    g_cfg.titles = kf_bool(kf, "windows", "titles", TRUE);
    g_cfg.all_desktops = kf_bool(kf, "windows", "all-desktops", FALSE);
    g_cfg.notify_enabled = kf_bool(kf, "notify", "enabled", TRUE);
    g_cfg.notify_timeout = CLAMP(kf_int(kf, "notify", "timeout", 5), 1, 60);
    g_key_file_free(kf);
}

/* ---------- geometry ---------- */

static int panel_y(const GdkRectangle *geo, int height, gboolean bottom) {
    return bottom ? geo->y + geo->height - height : geo->y;
}

static double panel_opacity_alpha(int opacity) {
    return CLAMP(opacity, 0, 100) / 100.0;
}

/* RGBA visual + CSS alpha only when there is a compositor to blend with
 * and an opacity below 100; opacity 100 keeps the plain opaque path. */
static gboolean panel_uses_alpha(void) {
    return g_composited && g_cfg.opacity < 100;
}

/* Number of non-empty lines in spk-up --check's packages.up (0 if missing). */
static int updates_count(const char *path) {
    char *data = NULL;
    if (!path || !g_file_get_contents(path, &data, NULL, NULL))
        return 0;
    char **lines = g_strsplit(data, "\n", -1);
    g_free(data);
    int count = 0;
    for (int i = 0; lines[i]; i++) {
        g_strstrip(lines[i]);
        if (*lines[i]) count++;
    }
    g_strfreev(lines);
    return count;
}

static void panel_updates_apply(Panel *p) {
    if (!p->upd_btn) return;
    if (g_upd_count > 0) {
        char *tip = g_strdup_printf(
            ngettext("%d update available", "%d updates available", g_upd_count),
            g_upd_count);
        gtk_widget_set_tooltip_text(p->upd_btn, tip);
        g_free(tip);
    }
    gtk_widget_set_visible(p->upd_btn, g_upd_count > 0);
}

static void updates_refresh(void) {
    g_upd_count = updates_count(PKGS_UP);
    for (int i = 0; i < g_npanels; i++)
        panel_updates_apply(&g_panels[i]);
}

static int popup_y(const GdkRectangle *geo, int panel_h, int popup_h, int gap,
                   gboolean bottom) {
    if (bottom)
        return geo->y + geo->height - panel_h - popup_h - gap;
    return geo->y + panel_h + gap;
}

static void panel_strut_fill(long s[12], const GdkRectangle *geo, int height,
                             gboolean bottom, int root_h) {
    memset(s, 0, 12 * sizeof *s);
    if (bottom) {
        s[3] = root_h - (geo->y + geo->height) + height;
        s[10] = geo->x;
        s[11] = geo->x + geo->width - 1;
    } else {
        s[2] = geo->y + height;
        s[8] = geo->x;
        s[9] = geo->x + geo->width - 1;
    }
}

/* ---------- X helpers ---------- */

static Atom xa(const char *name) {
    return XInternAtom(g_xdpy, name, False);
}

/* Property data (XFree it) or NULL; *n = item count. Errors trapped:
 * client windows vanish at any time. */
static unsigned char *xprop(Window w, Atom prop, Atom type, unsigned long *n) {
    Atom actual = None;
    int fmt = 0;
    unsigned long items = 0, extra = 0;
    unsigned char *data = NULL;
    GdkDisplay *d = gdk_display_get_default();
    gdk_x11_display_error_trap_push(d);
    int st = XGetWindowProperty(g_xdpy, w, prop, 0, 1L << 22, False, type,
            &actual, &fmt, &items, &extra, &data);
    gdk_x11_display_error_trap_pop_ignored(d);
    if (st != Success || !data)
        return NULL;
    if (actual == None || (type != AnyPropertyType && actual != type) || !items) {
        XFree(data);
        return NULL;
    }
    if (n) *n = items;
    return data;
}

static gboolean xcard(Window w, Atom prop, unsigned long *out) {
    unsigned long n = 0;
    unsigned long *d = (unsigned long *)xprop(w, prop, XA_CARDINAL, &n);
    if (!d) return FALSE;
    *out = d[0];
    XFree(d);
    return TRUE;
}

static void xmsg(Window w, Atom type, long l0, long l1, long l2) {
    XEvent e;
    memset(&e, 0, sizeof e);
    e.xclient.type = ClientMessage;
    e.xclient.window = w;
    e.xclient.message_type = type;
    e.xclient.format = 32;
    e.xclient.data.l[0] = l0;
    e.xclient.data.l[1] = l1;
    e.xclient.data.l[2] = l2;
    GdkDisplay *d = gdk_display_get_default();
    gdk_x11_display_error_trap_push(d);
    XSendEvent(g_xdpy, g_root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(g_xdpy);
    gdk_x11_display_error_trap_pop_ignored(d);
}

/* Pseudo-transparency: cocon-files publishes the wallpaper as the root
 * pixmap (_XROOTPMAP_ID, Esetroot style) for panels. Blend the panel
 * rect of that pixmap with the theme background by [panel] opacity, so
 * it works without a compositor (the SliTaz default). */
static Pixmap root_pixmap(void) {
    unsigned long n = 0;
    Pixmap pm = None;
    unsigned long *d = (unsigned long *)xprop(g_root, A_ROOTPMAP, XA_PIXMAP, &n);
    if (d) {
        if (n) pm = (Pixmap)d[0];
        XFree(d);
    }
    if (!pm) {
        d = (unsigned long *)xprop(g_root, A_ESETROOT, XA_PIXMAP, &n);
        if (d) {
            if (n) pm = (Pixmap)d[0];
            XFree(d);
        }
    }
    return pm;
}

static cairo_surface_t *panel_bg_surface(const Panel *p, int w, int h) {
    if (w < 1 || h < 1) return NULL;
    cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    if (!img) return NULL;
    cairo_t *cr = cairo_create(img);
    double alpha = panel_opacity_alpha(g_cfg.opacity);
    Pixmap pm = alpha < 1.0 ? root_pixmap() : None;
    gboolean wallpaper = FALSE;
    if (pm) {
        int sn = DefaultScreen(g_xdpy);
        int rw = DisplayWidth(g_xdpy, sn), rh = DisplayHeight(g_xdpy, sn);
        cairo_surface_t *root = cairo_xlib_surface_create(g_xdpy, pm,
                DefaultVisual(g_xdpy, sn), rw, rh);
        if (cairo_surface_status(root) == CAIRO_STATUS_SUCCESS) {
            int py = panel_y(&p->geo, g_cfg.height, g_cfg.bottom);
            cairo_set_source_surface(cr, root, -p->geo.x, -py);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
            cairo_paint(cr);
            wallpaper = TRUE;
        }
        cairo_surface_destroy(root);
    }
    cairo_set_source_rgba(cr, g_bgc.red, g_bgc.green, g_bgc.blue,
                          wallpaper ? alpha : 1.0);
    cairo_paint(cr);
    cairo_destroy(cr);
    return img;
}

static void panel_set_bg(Panel *p) {
    if (panel_uses_alpha()) return; /* CSS rgba + RGBA visual */
    if (!p->win || !gtk_widget_get_realized(p->win)) return;
    GdkWindow *gw = gtk_widget_get_window(p->win);
    if (!gw) return;
    if (g_cfg.opacity >= 100) {
        /* default setup: no image surface, just the theme colour */
        if (p->bg_pat) { cairo_pattern_destroy(p->bg_pat); p->bg_pat = NULL; }
        if (p->bg_surf) { cairo_surface_destroy(p->bg_surf); p->bg_surf = NULL; }
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        gdk_window_set_background_rgba(gw, &g_bgc);
        G_GNUC_END_IGNORE_DEPRECATIONS
        gtk_widget_queue_draw(p->win);
        return;
    }
    cairo_surface_t *surf = panel_bg_surface(p, p->geo.width, g_cfg.height);
    if (!surf) return;
    cairo_pattern_t *pat = cairo_pattern_create_for_surface(surf);
    if (!pat) { cairo_surface_destroy(surf); return; }
    cairo_pattern_set_extend(pat, CAIRO_EXTEND_NONE);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gdk_window_set_background_pattern(gw, pat);
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (p->bg_pat) cairo_pattern_destroy(p->bg_pat);
    if (p->bg_surf) cairo_surface_destroy(p->bg_surf);
    p->bg_pat = pat;
    p->bg_surf = surf;
    gtk_widget_queue_draw(p->win);
}

static void panels_bg_refresh(void) {
    for (int i = 0; i < g_npanels; i++)
        panel_set_bg(&g_panels[i]);
}

/* our own GDK windows (panels, calendar) are never listed nor watched:
 * XSelectInput on them would replace GDK's event mask */
static gboolean is_own(Window w) {
    return gdk_x11_window_lookup_for_display(gdk_display_get_default(), w) != NULL;
}

/* ---------- window properties ---------- */

static char *read_title(Window w) {
    unsigned long n = 0;
    char *d = (char *)xprop(w, A_WM_NAME, A_UTF8, &n);
    if (d) {
        char *s = g_utf8_make_valid(d, n);
        XFree(d);
        return s;
    }
    char *name = NULL;
    GdkDisplay *gd = gdk_display_get_default();
    gdk_x11_display_error_trap_push(gd);
    XFetchName(g_xdpy, w, &name);
    gdk_x11_display_error_trap_pop_ignored(gd);
    if (name) {
        char *s = g_convert(name, -1, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
        XFree(name);
        if (s) return s;
    }
    return g_strdup("");
}

/* _NET_WM_ICON: smallest image >= ICON_PX, else the biggest one */
static GdkPixbuf *read_net_icon(Window w) {
    unsigned long n = 0;
    unsigned long *d = (unsigned long *)xprop(w, A_WM_ICON, XA_CARDINAL, &n);
    if (!d) return NULL;
    unsigned long i = 0, best = 0, bw = 0, bh = 0;
    long score = G_MAXLONG;
    while (i + 2 < n) {
        unsigned long iw = d[i], ih = d[i + 1];
        if (!iw || !ih || iw > 1024 || ih > 1024 || i + 2 + iw * ih > n)
            break;
        long s = iw >= ICON_PX ? (long)(iw - ICON_PX) : 10000 + (long)(ICON_PX - iw);
        if (s < score) { score = s; best = i; bw = iw; bh = ih; }
        i += 2 + iw * ih;
    }
    GdkPixbuf *pb = NULL;
    if (bw) {
        guchar *px = g_malloc(bw * bh * 4);
        for (unsigned long k = 0; k < bw * bh; k++) {
            unsigned long argb = d[best + 2 + k];
            px[4 * k]     = (argb >> 16) & 0xff;
            px[4 * k + 1] = (argb >> 8) & 0xff;
            px[4 * k + 2] = argb & 0xff;
            px[4 * k + 3] = (argb >> 24) & 0xff;
        }
        GdkPixbuf *raw = gdk_pixbuf_new_from_data(px, GDK_COLORSPACE_RGB, TRUE, 8,
                bw, bh, bw * 4, (GdkPixbufDestroyNotify)g_free, NULL);
        if (bw == ICON_PX && bh == ICON_PX)
            pb = raw;
        else {
            pb = gdk_pixbuf_scale_simple(raw, ICON_PX, ICON_PX, GDK_INTERP_BILINEAR);
            g_object_unref(raw);
        }
    }
    XFree(d);
    return pb;
}

static GdkPixbuf *theme_icon(const char *name) {
    if (!name || !*name) return NULL;
    char *low = g_ascii_strdown(name, -1);
    GdkPixbuf *pb = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), low,
            ICON_PX, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    g_free(low);
    return pb;
}

static GdkPixbuf *read_icon(Window w) {
    GdkPixbuf *pb = read_net_icon(w);
    if (pb) return pb;
    XClassHint ch = { NULL, NULL };
    GdkDisplay *gd = gdk_display_get_default();
    gdk_x11_display_error_trap_push(gd);
    Status ok = XGetClassHint(g_xdpy, w, &ch);
    gdk_x11_display_error_trap_pop_ignored(gd);
    if (ok) {
        pb = theme_icon(ch.res_class);
        if (!pb) pb = theme_icon(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
        if (ch.res_name) XFree(ch.res_name);
    }
    return pb ? pb : theme_icon("application-x-executable");
}

/* listed = normal (or parentless dialog) and not skip-taskbar;
 * also reads minimized and urgent */
static void read_state(Task *t) {
    unsigned long n = 0;
    gboolean skip = FALSE;
    t->hidden = t->urgent = FALSE;
    Atom *a = (Atom *)xprop(t->xid, A_WM_STATE, XA_ATOM, &n);
    if (a) {
        Atom s_skip = xa("_NET_WM_STATE_SKIP_TASKBAR");
        Atom s_hid = xa("_NET_WM_STATE_HIDDEN");
        Atom s_urg = xa("_NET_WM_STATE_DEMANDS_ATTENTION");
        for (unsigned long i = 0; i < n; i++) {
            if (a[i] == s_skip) skip = TRUE;
            else if (a[i] == s_hid) t->hidden = TRUE;
            else if (a[i] == s_urg) t->urgent = TRUE;
        }
        XFree(a);
    }
    GdkDisplay *gd = gdk_display_get_default();
    gdk_x11_display_error_trap_push(gd);
    XWMHints *h = XGetWMHints(g_xdpy, t->xid);
    Window parent = None;
    Bool transient = XGetTransientForHint(g_xdpy, t->xid, &parent);
    gdk_x11_display_error_trap_pop_ignored(gd);
    if (h) {
        if (h->flags & XUrgencyHint) t->urgent = TRUE;
        XFree(h);
    }

    gboolean normal = !transient;
    a = (Atom *)xprop(t->xid, xa("_NET_WM_WINDOW_TYPE"), XA_ATOM, &n);
    if (a) {
        Atom t_norm = xa("_NET_WM_WINDOW_TYPE_NORMAL");
        Atom t_dlg = xa("_NET_WM_WINDOW_TYPE_DIALOG");
        normal = (a[0] == t_norm) || (a[0] == t_dlg && !transient);
        XFree(a);
    }
    t->listed = normal && !skip;
}

/* ---------- window actions ---------- */

static Task *task_find(Window w) {
    for (GList *l = g_tasks; l; l = l->next)
        if (((Task *)l->data)->xid == w) return l->data;
    return NULL;
}

/* A task is usable when at least half of its client area is on one of the
 * current monitors.  A window left at the old position of a removed output
 * may still have a few pixels on a remaining screen; that is not usable. */
static gboolean win_visible(Window w) {
    XWindowAttributes a;
    int x = 0, y = 0;
    Window child;
    if (!XGetWindowAttributes(g_xdpy, w, &a) ||
        !XTranslateCoordinates(g_xdpy, w, g_root, 0, 0, &x, &y, &child))
        return TRUE;

    GdkDisplay *d = gdk_display_get_default();
    long visible = 0, area = (long)a.width * a.height;
    for (int i = 0; i < gdk_display_get_n_monitors(d); i++) {
        GdkMonitor *m = gdk_display_get_monitor(d, i);
        GdkRectangle g;
        if (!m) continue;
        gdk_monitor_get_geometry(m, &g);
        int ix = MAX(0, MIN(x + a.width, g.x + g.width) - MAX(x, g.x));
        int iy = MAX(0, MIN(y + a.height, g.y + g.height) - MAX(y, g.y));
        visible += (long)ix * iy;
    }
    return area > 0 && visible * 2 >= area;
}

static void win_reposition(Window w) {
    XWindowAttributes a;
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    GdkRectangle g;
    if (!XGetWindowAttributes(g_xdpy, w, &a)) return;
    if (!m) m = gdk_display_get_monitor(d, 0);
    if (!m) return;
    gdk_monitor_get_geometry(m, &g);
    int x = g.x + 40;
    int y = g.y + g_cfg.height + 40;
    if (a.width >= g.width) x = g.x;
    if (a.height + g_cfg.height >= g.height) y = g.y + g_cfg.height;
    XMoveWindow(g_xdpy, w, x, y);
    XFlush(g_xdpy);
}

static void tasks_rehome(void) {
    for (GList *l = g_tasks; l; l = l->next) {
        Task *t = l->data;
        if (t->listed && !win_visible(t->xid))
            win_reposition(t->xid);
    }
}

static void win_activate(Window w) {
    if (!win_visible(w))
        win_reposition(w);
    xmsg(w, A_ACTIVE, 2, gtk_get_current_event_time(), 0);
}

static void win_minimize(Window w) {
    GdkDisplay *gd = gdk_display_get_default();
    gdk_x11_display_error_trap_push(gd);
    XIconifyWindow(g_xdpy, w, DefaultScreen(g_xdpy));
    XFlush(g_xdpy);
    gdk_x11_display_error_trap_pop_ignored(gd);
}

static void win_close(Window w) {
    xmsg(w, xa("_NET_CLOSE_WINDOW"), gtk_get_current_event_time(), 2, 0);
}

static void win_toggle_max(Window w) {
    xmsg(w, A_WM_STATE, 2, xa("_NET_WM_STATE_MAXIMIZED_VERT"),
         xa("_NET_WM_STATE_MAXIMIZED_HORZ"));
}

static gboolean win_maximized(Window w) {
    unsigned long n = 0;
    gboolean max = FALSE;
    Atom *a = (Atom *)xprop(w, A_WM_STATE, XA_ATOM, &n);
    if (a) {
        Atom mv = xa("_NET_WM_STATE_MAXIMIZED_VERT");
        for (unsigned long i = 0; i < n; i++)
            if (a[i] == mv) max = TRUE;
        XFree(a);
    }
    return max;
}

static void win_to_desktop(Window w, unsigned long desk) {
    xmsg(w, A_WM_DESKTOP, desk, 2, 0);
}

static void desk_switch(unsigned long desk) {
    if (desk < g_ndesks)
        xmsg(g_root, A_CUR_DESK, desk, gtk_get_current_event_time(), 0);
}

/* ---------- window list ---------- */

static void task_style(Task *t) {
    for (int p = 0; p < g_npanels; p++) {
        if (!t->btn[p]) continue;
        GtkStyleContext *c = gtk_widget_get_style_context(t->btn[p]);
        if (t->xid == g_active && !t->hidden)
            gtk_style_context_add_class(c, "active");
        else
            gtk_style_context_remove_class(c, "active");
        if (t->hidden) gtk_style_context_add_class(c, "minimized");
        else gtk_style_context_remove_class(c, "minimized");
        if (t->urgent && t->xid != g_active) gtk_style_context_add_class(c, "urgent");
        else gtk_style_context_remove_class(c, "urgent");
    }
}

static void task_set_title(Task *t) {
    for (int p = 0; p < g_npanels; p++) {
        if (!t->btn[p]) continue;
        gtk_label_set_text(GTK_LABEL(t->lbl[p]), t->title);
        gtk_widget_set_tooltip_text(t->btn[p], t->title);
    }
}

static void task_set_icon(Task *t) {
    for (int p = 0; p < g_npanels; p++)
        if (t->btn[p])
            gtk_image_set_from_pixbuf(GTK_IMAGE(t->img[p]), t->icon);
}

/* gtk_widget_destroy() returns void: cast to a GSourceFunc, the idle
 * source got whatever was left in the return register and, on i486,
 * ran again forever (panel at 100% CPU after any right-click menu) */
static gboolean menu_destroy_idle(gpointer m) {
    gtk_widget_destroy(m);
    return G_SOURCE_REMOVE;
}

static void menu_destroy(GtkMenuShell *m, gpointer u) {
    (void)u;
    g_idle_add(menu_destroy_idle, m);
}

static void on_menu_min(GtkMenuItem *i, gpointer u) {
    (void)i;
    Window w = GPOINTER_TO_SIZE(u);
    Task *t = task_find(w);
    if (t && t->hidden) win_activate(w);
    else win_minimize(w);
}

static void on_menu_max(GtkMenuItem *i, gpointer u) {
    (void)i;
    win_toggle_max(GPOINTER_TO_SIZE(u));
}

static void on_menu_close(GtkMenuItem *i, gpointer u) {
    (void)i;
    win_close(GPOINTER_TO_SIZE(u));
}

static void on_menu_desk(GtkMenuItem *i, gpointer u) {
    unsigned long desk = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(i), "desk"));
    win_to_desktop(GPOINTER_TO_SIZE(u), desk);
}

static GtkWidget *menu_item(GtkWidget *menu, const char *label, GCallback cb, Window w) {
    GtkWidget *it = gtk_menu_item_new_with_label(label);
    g_signal_connect(it, "activate", cb, GSIZE_TO_POINTER(w));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    return it;
}

static void task_menu(Task *t, GtkWidget *btn, GdkEvent *ev) {
    GtkWidget *menu = gtk_menu_new();
    menu_item(menu, t->hidden ? _("Restore") : _("Minimize"),
              G_CALLBACK(on_menu_min), t->xid);
    menu_item(menu, win_maximized(t->xid) ? _("Unmaximize") : _("Maximize"),
              G_CALLBACK(on_menu_max), t->xid);
    if (g_ndesks > 1) {
        GtkWidget *it = gtk_menu_item_new_with_label(_("Move to desktop"));
        GtkWidget *sub = gtk_menu_new();
        for (unsigned long d = 0; d < g_ndesks; d++) {
            char *l = g_strdup_printf(_("Desktop %lu"), d + 1);
            GtkWidget *si = menu_item(sub, l, G_CALLBACK(on_menu_desk), t->xid);
            g_object_set_data(G_OBJECT(si), "desk", GUINT_TO_POINTER(d));
            gtk_widget_set_sensitive(si, d != t->desktop);
            g_free(l);
        }
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(it), sub);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    menu_item(menu, _("Close"), G_CALLBACK(on_menu_close), t->xid);
    g_signal_connect(menu, "deactivate", G_CALLBACK(menu_destroy), NULL);
    gtk_widget_show_all(menu);
    GdkGravity anchor = g_cfg.bottom ? GDK_GRAVITY_NORTH_WEST : GDK_GRAVITY_SOUTH_WEST;
    GdkGravity gravity = g_cfg.bottom ? GDK_GRAVITY_SOUTH_WEST : GDK_GRAVITY_NORTH_WEST;
    gtk_menu_popup_at_widget(GTK_MENU(menu), btn, anchor, gravity, ev);
}

static void on_task_clicked(GtkButton *b, gpointer u) {
    (void)b;
    Window w = GPOINTER_TO_SIZE(u);
    Task *t = task_find(w);
    if (!t) return;
    if (w == g_active && !t->hidden && win_visible(w))
        win_minimize(w);
    else
        win_activate(w);
}

static gboolean on_task_press(GtkWidget *b, GdkEventButton *e, gpointer u) {
    Task *t = task_find(GPOINTER_TO_SIZE(u));
    if (!t || e->type != GDK_BUTTON_PRESS) return FALSE;
    if (e->button == 2) { win_close(t->xid); return TRUE; }
    if (e->button == 3) { task_menu(t, b, (GdkEvent *)e); return TRUE; }
    return FALSE;
}

static void task_button(Task *t, int p) {
    GtkWidget *b = gtk_button_new();
    gtk_widget_set_can_focus(b, FALSE);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "task");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *img = gtk_image_new_from_pixbuf(t->icon);
    GtkWidget *lbl = gtk_label_new(t->title);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), TITLE_CHARS);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(b), box);
    gtk_widget_set_tooltip_text(b, t->title);
    g_signal_connect(b, "clicked", G_CALLBACK(on_task_clicked), GSIZE_TO_POINTER(t->xid));
    g_signal_connect(b, "button-press-event", G_CALLBACK(on_task_press),
                     GSIZE_TO_POINTER(t->xid));
    gtk_widget_show_all(b);
    if (!g_cfg.titles) gtk_widget_hide(lbl);
    gtk_box_pack_start(GTK_BOX(g_panels[p].tasks), b, FALSE, TRUE, 0);  /* fills its share */
    t->btn[p] = b;
    t->img[p] = img;
    t->lbl[p] = lbl;
}

static void task_unbutton(Task *t) {
    for (int p = 0; p < MAX_PANELS; p++) {
        if (t->btn[p]) gtk_widget_destroy(t->btn[p]);
        t->btn[p] = t->img[p] = t->lbl[p] = NULL;
    }
}

static void task_free(Task *t) {
    task_unbutton(t);
    g_free(t->title);
    if (t->icon) g_object_unref(t->icon);
    g_free(t);
}

static gboolean task_shown(Task *t) {
    return t->listed && (g_cfg.all_desktops || t->desktop == g_cur_desk
                         || t->desktop == 0xFFFFFFFF);
}

static void on_desk_clicked(GtkButton *b, gpointer u) {
    (void)b;
    desk_switch(GPOINTER_TO_UINT(u));
}

static void desks_fill(Panel *p) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(p->desks));
    for (GList *l = kids; l; l = l->next)
        gtk_widget_destroy(l->data);
    g_list_free(kids);
    if (g_ndesks < 2) { gtk_widget_hide(p->desks); return; }
    for (unsigned long d = 0; d < g_ndesks && d < 32; d++) {
        GtkWidget *b = gtk_button_new();
        gtk_widget_set_can_focus(b, FALSE);
        gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        GtkStyleContext *c = gtk_widget_get_style_context(b);
        gtk_style_context_add_class(c, "desk");
        if (d == g_cur_desk) gtk_style_context_add_class(c, "current");
        char *tip = g_strdup_printf(_("Desktop %lu"), d + 1);
        gtk_widget_set_tooltip_text(b, tip);
        g_free(tip);
        g_signal_connect(b, "clicked", G_CALLBACK(on_desk_clicked), GUINT_TO_POINTER(d));
        gtk_box_pack_start(GTK_BOX(p->desks), b, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(p->desks);
}

/* (re)build every panel's window list from g_tasks */
static void tasks_fill(void) {
    for (GList *l = g_tasks; l; l = l->next)
        task_unbutton(l->data);
    for (int p = 0; p < g_npanels; p++) {
        desks_fill(&g_panels[p]);
        for (GList *l = g_tasks; l; l = l->next) {
            Task *t = l->data;
            if (task_shown(t)) task_button(t, p);
        }
    }
    for (GList *l = g_tasks; l; l = l->next)
        task_style(l->data);
}

static void read_active(void) {
    unsigned long n = 0;
    Window *w = (Window *)xprop(g_root, A_ACTIVE, XA_WINDOW, &n);
    g_active = w ? w[0] : None;
    if (w) XFree(w);
}

/* re-read the client list and desktops, keep known tasks */
static gboolean tasks_sync(gpointer u) {
    (void)u;
    g_sync_id = 0;
    if (!xcard(g_root, A_NUM_DESKS, &g_ndesks)) g_ndesks = 1;
    if (!xcard(g_root, A_CUR_DESK, &g_cur_desk)) g_cur_desk = 0;
    read_active();

    unsigned long n = 0;
    Window *list = (Window *)xprop(g_root, A_CLIENT_LIST, XA_WINDOW, &n);
    GList *old = g_tasks, *now = NULL;
    GdkDisplay *gd = gdk_display_get_default();
    for (unsigned long i = 0; list && i < n; i++) {
        Window w = list[i];
        if (is_own(w)) continue;
        Task *t = NULL;
        for (GList *l = old; l; l = l->next)
            if (((Task *)l->data)->xid == w) {
                t = l->data;
                old = g_list_delete_link(old, l);
                break;
            }
        if (!t) {
            t = g_new0(Task, 1);
            t->xid = w;
            gdk_x11_display_error_trap_push(gd);
            XSelectInput(g_xdpy, w, PropertyChangeMask);
            gdk_x11_display_error_trap_pop_ignored(gd);
            t->title = read_title(w);
            t->icon = read_icon(w);
            read_state(t);
        }
        if (!xcard(w, A_WM_DESKTOP, &t->desktop)) t->desktop = g_cur_desk;
        now = g_list_append(now, t);
    }
    if (list) XFree(list);
    g_list_free_full(old, (GDestroyNotify)task_free);
    g_tasks = now;
    tasks_fill();
    DBG("sync: %u windows, desktop %lu/%lu\n", g_list_length(g_tasks),
        g_cur_desk + 1, g_ndesks);
    return G_SOURCE_REMOVE;
}

static void sync_later(void) {
    if (!g_sync_id)
        g_sync_id = g_idle_add(tasks_sync, NULL);
}

static gboolean tray_event(XEvent *e);

static GdkFilterReturn xfilter(GdkXEvent *xev, GdkEvent *ev, gpointer u) {
    (void)ev; (void)u;
    XEvent *e = (XEvent *)xev;
    if (tray_event(e))
        return GDK_FILTER_REMOVE;
    if (e->type != PropertyNotify)
        return GDK_FILTER_CONTINUE;
    Window w = e->xproperty.window;
    Atom a = e->xproperty.atom;
    if (w == g_root) {
        if (a == A_CLIENT_LIST || a == A_CUR_DESK || a == A_NUM_DESKS)
            sync_later();
        else if (a == A_ROOTPMAP || a == A_ESETROOT)
            panels_bg_refresh();
        else if (a == A_ACTIVE) {
            read_active();
            for (GList *l = g_tasks; l; l = l->next)
                task_style(l->data);
        }
        return GDK_FILTER_CONTINUE;
    }
    Task *t = task_find(w);
    if (!t)
        return GDK_FILTER_CONTINUE;
    if (a == A_WM_NAME || a == XA_WM_NAME) {
        g_free(t->title);
        t->title = read_title(w);
        task_set_title(t);
    } else if (a == A_WM_ICON) {
        if (t->icon) g_object_unref(t->icon);
        t->icon = read_icon(w);
        task_set_icon(t);
    } else if (a == A_WM_STATE || a == XA_WM_HINTS || a == xa("_NET_WM_WINDOW_TYPE")) {
        gboolean was = t->listed;
        read_state(t);
        if (was != t->listed) sync_later();
        else task_style(t);
    } else if (a == A_WM_DESKTOP) {
        sync_later();
    }
    return GDK_FILTER_CONTINUE;
}

/* ---------- clock ---------- */

/* strftime, not g_date_time_format: glibc 2.20 has no standalone month
 * names (alt_mon), so GLib falls back to its own catalogs, not shipped on
 * SliTaz, and prints English months next to French days. */
static char *tfmt(GDateTime *dt, const char *fmt) {
    time_t t = (time_t)g_date_time_to_unix(dt);
    struct tm tm;
    char buf[256];
    /* localtime_r alone keeps the zone read at startup: tzset() sees a new
     * /etc/localtime, the clock follows a zone change at the next tick */
    tzset();
    localtime_r(&t, &tm);
    if (!strftime(buf, sizeof buf, fmt, &tm))
        return g_strdup("");
    char *u = g_locale_to_utf8(buf, -1, NULL, NULL, NULL);
    return u ? u : g_utf8_make_valid(buf, -1);
}

static gboolean locale_12h(void) {
    const char *f = nl_langinfo(T_FMT);
    return f && (strstr(f, "%p") || strstr(f, "%r") || strstr(f, "%I") || strstr(f, "%l"));
}

static void clock_update(void) {
    GDateTime *now = g_date_time_new_now_local();
    char *markup;
    if (g_cfg.format) {
        char *s = tfmt(now, g_cfg.format);
        markup = s ? g_markup_escape_text(s, -1) : g_strdup("?");
        g_free(s);
    } else {
        gboolean h12 = locale_12h();
        const char *tf = g_cfg.seconds ? (h12 ? "%-l:%M:%S %p" : "%H:%M:%S")
                                       : (h12 ? "%-l:%M %p" : "%H:%M");
        char *t = tfmt(now, tf);
        char *te = g_markup_escape_text(t ? t : "", -1);
        if (g_cfg.date) {
            /* TRANSLATORS: strftime() date shown before the time in the
               panel clock. Keep the % codes, order them for your language:
               %a weekday, %-d day, %b month name, %-m month number. */
            /* xgettext:no-c-format */
            char *d = tfmt(now, _("%a %-d %b"));
            char *de = g_markup_escape_text(d ? d : "", -1);
            markup = g_strdup_printf("%s   %s", de, te);
            g_free(d);
            g_free(de);
        } else
            markup = g_strdup(te);
        g_free(t);
        g_free(te);
    }
    for (int p = 0; p < g_npanels; p++)
        gtk_label_set_markup(GTK_LABEL(g_panels[p].clock_lbl), markup);
    g_free(markup);
    g_date_time_unref(now);
}

/* fire just after the next second/minute boundary, re-armed every tick
 * so the clock never drifts (and catches up after a resume) */
static gboolean clock_tick(gpointer u);

static void clock_arm(void) {
    gint64 period = g_cfg.seconds ? G_USEC_PER_SEC : 60 * G_USEC_PER_SEC;
    gint64 now = g_get_real_time();
    guint ms = (guint)((period - now % period) / 1000) + 20;
    if (g_clock_id) g_source_remove(g_clock_id);
    g_clock_id = g_timeout_add(ms, clock_tick, NULL);
}

static gboolean clock_tick(gpointer u) {
    (void)u;
    g_clock_id = 0;
    clock_update();
    clock_arm();
    return G_SOURCE_REMOVE;
}

/* used by the notifications, defined with the calendar below */
static GtkWidget *g_cal;
static void cal_hide(void);

/* ---------- notifications ---------- */

/* org.freedesktop.Notifications 1.2 server: popups top-right of the
 * primary monitor under the panel, history (last NOTIF_HISTORY) and Do Not
 * Disturb in the clock popup. Owned without replacing anyone: if another
 * daemon has the name, the panel waits in the D-Bus queue. */

#define NOTIF_PATH  "/org/freedesktop/Notifications"
#define NOTIF_IFACE "org.freedesktop.Notifications"
#define NOTIF_W 360
#define NOTIF_ICON 48
#define NOTIF_POPUPS 3
#define NOTIF_HISTORY 20

typedef struct {
    guint      id;
    char      *app;
    char      *summary;
    char      *body;        /* valid Pango markup */
    char      *icon;        /* icon name or file path, may be NULL */
    GdkPixbuf *pix;         /* image-data hint */
    char     **actions;     /* key, label, key, label, ... */
    int        urgency;     /* 0 low, 1 normal, 2 critical */
    int        timeout;     /* ms, 0 = stays */
    gboolean   transient, resident, closed;
    gint64     time;        /* g_get_real_time() */
    GtkWidget *popup;
    guint      timer;
} Notif;

static GDBusConnection *g_bus;
static guint     g_notif_next = 1;
static GList    *g_notifs;        /* newest first: on screen + history */
static GList    *g_popups;        /* on screen, oldest first */
static gboolean  g_dnd, g_unseen;
static GtkWidget *g_hist_list, *g_hist_empty, *g_hist_clear;

static const char NOTIF_XML[] =
    "<node><interface name='" NOTIF_IFACE "'>"
    "<method name='GetCapabilities'><arg type='as' direction='out'/></method>"
    "<method name='Notify'>"
    "<arg type='s' direction='in'/><arg type='u' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='s' direction='in'/><arg type='as' direction='in'/>"
    "<arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
    "<arg type='u' direction='out'/></method>"
    "<method name='CloseNotification'><arg type='u' direction='in'/></method>"
    "<method name='GetServerInformation'>"
    "<arg type='s' direction='out'/><arg type='s' direction='out'/>"
    "<arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
    "<signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
    "<signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
    "</interface></node>";

static void history_refresh(void);
static void clock_marks(void);

static void notif_free(Notif *n) {
    if (n->timer) g_source_remove(n->timer);
    if (n->popup) gtk_widget_destroy(n->popup);
    g_free(n->app);
    g_free(n->summary);
    g_free(n->body);
    g_free(n->icon);
    if (n->pix) g_object_unref(n->pix);
    g_strfreev(n->actions);
    g_free(n);
}

static Notif *notif_find(guint id) {
    for (GList *l = g_notifs; l; l = l->next)
        if (((Notif *)l->data)->id == id) return l->data;
    return NULL;
}

static void notif_emit(const char *sig, GVariant *args) {
    if (g_bus)
        g_dbus_connection_emit_signal(g_bus, NULL, NOTIF_PATH, NOTIF_IFACE, sig, args, NULL);
    else
        g_variant_unref(g_variant_ref_sink(args));
}

static gboolean notif_has_default(Notif *n) {
    for (int i = 0; n->actions && n->actions[i] && n->actions[i + 1]; i += 2)
        if (!strcmp(n->actions[i], "default")) return TRUE;
    return FALSE;
}

/* stack the popups, newest on top, top-right of the primary monitor
 * under the panel (above it when the panel is at the bottom) */
static void popups_layout(void) {
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    if (!m) m = gdk_display_get_monitor(d, 0);
    GdkRectangle geo = { 0, 0, 1024, 768 };
    if (m) gdk_monitor_get_geometry(m, &geo);
    int y = g_cfg.bottom
        ? geo.y + geo.height - g_cfg.height - 8
        : geo.y + g_cfg.height + 8;
    for (GList *l = g_list_last(g_popups); l; l = l->prev) {
        Notif *n = l->data;
        GtkRequisition req;
        gtk_widget_get_preferred_size(n->popup, NULL, &req);
        if (g_cfg.bottom) y -= req.height;
        gtk_window_move(GTK_WINDOW(n->popup), geo.x + geo.width - NOTIF_W - 8, y);
        y += g_cfg.bottom ? -8 : req.height + 8;
    }
}

static void popup_close(Notif *n) {
    if (n->timer) { g_source_remove(n->timer); n->timer = 0; }
    if (n->popup) { gtk_widget_destroy(n->popup); n->popup = NULL; }
    if (g_list_find(g_popups, n)) {
        g_popups = g_list_remove(g_popups, n);
        popups_layout();
    }
}

/* reason: 1 expired, 2 dismissed, 3 CloseNotification. Expired ones stay
 * in the history; forget drops it (and transient ones never stay). */
static void notif_close(Notif *n, guint reason, gboolean forget) {
    popup_close(n);
    if (!n->closed) {
        n->closed = TRUE;
        notif_emit("NotificationClosed", g_variant_new("(uu)", n->id, reason));
    }
    if (forget || n->transient) {
        g_notifs = g_list_remove(g_notifs, n);
        notif_free(n);
    }
    history_refresh();
    clock_marks();
}

static void notif_action(Notif *n, const char *key) {
    notif_emit("ActionInvoked", g_variant_new("(us)", n->id, key));
    if (n->resident) {
        popup_close(n);
        history_refresh();
    } else
        notif_close(n, 2, TRUE);
}

static gboolean on_popup_timeout(gpointer u) {
    Notif *n = u;
    n->timer = 0;
    notif_close(n, 1, FALSE);
    return G_SOURCE_REMOVE;
}

static void popup_arm(Notif *n) {
    if (n->timer) g_source_remove(n->timer);
    n->timer = n->timeout > 0 ? g_timeout_add(n->timeout, on_popup_timeout, n) : 0;
}

/* --- widgets shared by popups and history --- */

static GtkWidget *notif_icon(Notif *n, int size) {
    GdkPixbuf *pb = NULL;
    if (n->pix)
        pb = gdk_pixbuf_scale_simple(n->pix, size, size, GDK_INTERP_BILINEAR);
    else if (n->icon && n->icon[0] == '/')
        pb = gdk_pixbuf_new_from_file_at_scale(n->icon, size, size, TRUE, NULL);
    GtkWidget *img;
    if (pb) {
        img = gtk_image_new_from_pixbuf(pb);
        g_object_unref(pb);
    } else {
        /* the app's icon, else ours (cocon-icons), else the theme's;
         * never GTK's "image missing" (no theme here has
         * preferences-system-notifications) */
        GtkIconTheme *th = gtk_icon_theme_get_default();
        const char *name = n->icon && *n->icon && n->icon[0] != '/' ? n->icon : NULL;
        const char *alt[] = { "cocon-notification", "dialog-information" };
        for (int i = 0; (!name || !gtk_icon_theme_has_icon(th, name)) && i < 2; i++)
            name = alt[i];
        if (!gtk_icon_theme_has_icon(th, name)) {
            img = gtk_image_new();                   /* no icon at all */
            gtk_widget_set_size_request(img, 0, 0);
        } else {
            img = gtk_image_new_from_icon_name(name, GTK_ICON_SIZE_DIALOG);
            gtk_image_set_pixel_size(GTK_IMAGE(img), size);
        }
    }
    gtk_widget_set_valign(img, GTK_ALIGN_START);
    return img;
}

static GtkWidget *wrap_label(const char *text, gboolean markup, const char *cls, int lines) {
    GtkWidget *l = gtk_label_new(NULL);
    if (markup) gtk_label_set_markup(GTK_LABEL(l), text);
    else gtk_label_set_text(GTK_LABEL(l), text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 1);   /* wrap at the allocated width */
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_lines(GTK_LABEL(l), lines);
    gtk_widget_set_hexpand(l, TRUE);
    if (cls) gtk_style_context_add_class(gtk_widget_get_style_context(l), cls);
    return l;
}

static GtkWidget *close_button(void) {
    GtkWidget *b = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(b, FALSE);
    gtk_widget_set_valign(b, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "notif-close");
    return b;
}

/* "app" + optional time, summary, body; returns the text column */
static GtkWidget *notif_text(Notif *n, gboolean with_time, int body_lines, GtkWidget *close) {
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    /* notify-send (network.sh, tazvolume...) names itself: says nothing */
    const char *name = n->app && *n->app && strcmp(n->app, "notify-send") ? n->app : NULL;
    char *head;
    if (with_time) {
        GDateTime *dt = g_date_time_new_from_unix_local(n->time / G_USEC_PER_SEC);
        char *t = tfmt(dt, locale_12h() ? "%-l:%M %p" : "%H:%M");
        head = name ? g_strdup_printf("%s  ·  %s", name, t) : g_strdup(t);
        g_free(t);
        g_date_time_unref(dt);
    } else
        head = g_strdup(name ? name : "");
    GtkWidget *summary = wrap_label(n->summary, FALSE, "notif-summary", 2);
    if (*head) {
        GtkWidget *app = gtk_label_new(head);
        gtk_label_set_xalign(GTK_LABEL(app), 0.0);
        gtk_label_set_ellipsize(GTK_LABEL(app), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(app, TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(app), "notif-app");
        gtk_box_pack_start(GTK_BOX(top), app, TRUE, TRUE, 0);
    } else                          /* no header line: the summary takes it */
        gtk_box_pack_start(GTK_BOX(top), summary, TRUE, TRUE, 0);
    g_free(head);
    if (close) gtk_box_pack_end(GTK_BOX(top), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), top, FALSE, FALSE, 0);
    if (!gtk_widget_get_parent(summary))
        gtk_box_pack_start(GTK_BOX(v), summary, FALSE, FALSE, 0);
    if (n->body && *n->body)
        gtk_box_pack_start(GTK_BOX(v), wrap_label(n->body, TRUE, "notif-body", body_lines),
                           FALSE, FALSE, 0);
    return v;
}

/* --- popup --- */

static void on_popup_close(GtkButton *b, gpointer u) {
    (void)b;
    notif_close(u, 2, TRUE);
}

static void on_popup_action(GtkButton *b, gpointer u) {
    notif_action(u, g_object_get_data(G_OBJECT(b), "key"));
}

static gboolean on_popup_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    Notif *n = u;
    if (e->type != GDK_BUTTON_PRESS || e->button != 1) return FALSE;
    if (notif_has_default(n)) notif_action(n, "default");
    else notif_close(n, 2, FALSE);     /* seen: off the screen, kept in history */
    return TRUE;
}

static gboolean on_popup_cross(GtkWidget *w, GdkEventCrossing *e, gpointer u) {
    (void)w;
    Notif *n = u;
    if (e->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    if (e->type == GDK_ENTER_NOTIFY) {           /* hover pauses the timeout */
        if (n->timer) { g_source_remove(n->timer); n->timer = 0; }
    } else
        popup_arm(n);
    return FALSE;
}

static void corner_check(void);
static void round_window(GtkWidget *w);

static void popup_show(Notif *n) {
    corner_check();
    GtkWidget *w = gtk_window_new(GTK_WINDOW_POPUP);
    round_window(w);
    gtk_widget_set_name(w, "cocon-notif");
    gtk_window_set_type_hint(GTK_WINDOW(w), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
    gtk_widget_set_size_request(w, NOTIF_W, -1);
    if (n->urgency == 2)
        gtk_style_context_add_class(gtk_widget_get_style_context(w), "critical");

    GtkWidget *ev = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(ev), FALSE);
    gtk_widget_add_events(ev, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK
                              | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(ev, "button-press-event", G_CALLBACK(on_popup_press), n);
    g_signal_connect(ev, "enter-notify-event", G_CALLBACK(on_popup_cross), n);
    g_signal_connect(ev, "leave-notify-event", G_CALLBACK(on_popup_cross), n);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(outer), 14);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    GtkWidget *close = close_button();
    g_signal_connect(close, "clicked", G_CALLBACK(on_popup_close), n);
    gtk_box_pack_start(GTK_BOX(row), notif_icon(n, NOTIF_ICON), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), notif_text(n, FALSE, 4, close), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(outer), row, FALSE, FALSE, 0);

    GtkWidget *acts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(acts), TRUE);
    gboolean any = FALSE;
    for (int i = 0; n->actions && n->actions[i] && n->actions[i + 1]; i += 2) {
        if (!strcmp(n->actions[i], "default")) continue;
        GtkWidget *b = gtk_button_new_with_label(n->actions[i + 1]);
        gtk_widget_set_can_focus(b, FALSE);
        g_object_set_data_full(G_OBJECT(b), "key", g_strdup(n->actions[i]), g_free);
        g_signal_connect(b, "clicked", G_CALLBACK(on_popup_action), n);
        gtk_box_pack_start(GTK_BOX(acts), b, TRUE, TRUE, 0);
        any = TRUE;
    }
    if (any) gtk_box_pack_start(GTK_BOX(outer), acts, FALSE, FALSE, 0);
    else gtk_widget_destroy(acts);

    gtk_container_add(GTK_CONTAINER(ev), outer);
    gtk_container_add(GTK_CONTAINER(w), ev);
    n->popup = w;
    g_popups = g_list_append(g_popups, n);
    /* too many on screen: the oldest goes to the history */
    while (g_list_length(g_popups) > NOTIF_POPUPS)
        notif_close(g_popups->data, 1, FALSE);
    gtk_widget_show_all(w);
    popups_layout();
    popup_arm(n);
}

/* --- Notify --- */

/* body-markup subset: b, i, u kept; a and img stripped; anything Pango
 * does not parse is shown as plain text */
static char *clean_markup(const char *body) {
    if (!body || !*body) return g_strdup("");
    GRegex *re = g_regex_new("<a\\b[^>]*>|</a>|<img\\b[^>]*>", G_REGEX_CASELESS, 0, NULL);
    char *s = re ? g_regex_replace_literal(re, body, -1, 0, "", 0, NULL) : g_strdup(body);
    if (re) g_regex_unref(re);
    if (!pango_parse_markup(s, -1, 0, NULL, NULL, NULL, NULL)) {
        char *e = g_markup_escape_text(body, -1);
        g_free(s);
        s = e;
    }
    return s;
}

/* image-data hint: (iiibiiay) width, height, rowstride, alpha, bits, channels */
static GdkPixbuf *hint_pixbuf(GVariant *v) {
    if (!g_variant_is_of_type(v, G_VARIANT_TYPE("(iiibiiay)"))) return NULL;
    gint32 w, h, stride, bits, ch;
    gboolean alpha;
    GVariant *data;
    g_variant_get(v, "(iiibii@ay)", &w, &h, &stride, &alpha, &bits, &ch, &data);
    gsize len = 0;
    const guchar *px = g_variant_get_fixed_array(data, &len, 1);
    GdkPixbuf *pb = NULL;
    if (w > 0 && h > 0 && w <= 1024 && h <= 1024 && bits == 8 && ch == (alpha ? 4 : 3)
        && stride >= w * ch && len >= (gsize)stride * (h - 1) + (gsize)w * ch) {
        guchar *copy = g_memdup(px, len);
        pb = gdk_pixbuf_new_from_data(copy, GDK_COLORSPACE_RGB, alpha, 8, w, h, stride,
                                      (GdkPixbufDestroyNotify)g_free, NULL);
    }
    g_variant_unref(data);
    return pb;
}

static guint notif_notify(GVariant *p) {
    const char *app, *icon, *summary, *body;
    guint rid;
    gint32 expire;
    GVariant *acts, *hints;
    g_variant_get(p, "(&su&s&s&s@as@a{sv}i)", &app, &rid, &icon, &summary, &body,
                  &acts, &hints, &expire);

    Notif *n = rid ? notif_find(rid) : NULL;
    if (n) {                                   /* replaces_id: update in place */
        popup_close(n);
        g_notifs = g_list_remove(g_notifs, n);
        g_clear_pointer(&n->app, g_free);
        g_clear_pointer(&n->summary, g_free);
        g_clear_pointer(&n->body, g_free);
        g_clear_pointer(&n->icon, g_free);
        g_clear_object(&n->pix);
        g_clear_pointer(&n->actions, g_strfreev);
    } else {
        n = g_new0(Notif, 1);
        n->id = g_notif_next++;
        if (!g_notif_next) g_notif_next = 1;
    }
    g_notifs = g_list_prepend(g_notifs, n);
    n->app = g_strdup(app);
    n->summary = g_strdup(summary);
    n->body = clean_markup(body);
    n->actions = g_variant_dup_strv(acts, NULL);
    n->time = g_get_real_time();
    n->closed = FALSE;
    n->urgency = 1;
    n->transient = n->resident = FALSE;

    const char *path = NULL, *entry = NULL;
    GVariant *img = NULL;
    GVariantIter it;
    const char *key;
    GVariant *val;
    g_variant_iter_init(&it, hints);
    while (g_variant_iter_next(&it, "{&sv}", &key, &val)) {
        if (!strcmp(key, "urgency") && g_variant_is_of_type(val, G_VARIANT_TYPE_BYTE))
            n->urgency = g_variant_get_byte(val);
        else if (!strcmp(key, "transient") && g_variant_is_of_type(val, G_VARIANT_TYPE_BOOLEAN))
            n->transient = g_variant_get_boolean(val);
        else if (!strcmp(key, "resident") && g_variant_is_of_type(val, G_VARIANT_TYPE_BOOLEAN))
            n->resident = g_variant_get_boolean(val);
        else if ((!strcmp(key, "image-data") || !strcmp(key, "image_data")
                  || (!strcmp(key, "icon_data") && !img)) && !n->pix) {
            if (img) g_variant_unref(img);
            img = g_variant_ref(val);
        } else if ((!strcmp(key, "image-path") || !strcmp(key, "image_path"))
                   && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING))
            path = g_variant_get_string(val, NULL);
        else if (!strcmp(key, "desktop-entry") && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING))
            entry = g_variant_get_string(val, NULL);
        g_variant_unref(val);
    }
    if (img) { n->pix = hint_pixbuf(img); g_variant_unref(img); }
    /* icon: image-path, else app_icon, else the .desktop icon */
    const char *src = path && *path ? path : (icon && *icon ? icon : NULL);
    if (src && g_str_has_prefix(src, "file://"))
        n->icon = g_filename_from_uri(src, NULL, NULL);
    else if (src)
        n->icon = g_strdup(src);
    else if (entry && *entry) {
        char *id = g_strconcat(entry, g_str_has_suffix(entry, ".desktop") ? "" : ".desktop", NULL);
        GDesktopAppInfo *ai = g_desktop_app_info_new(id);
        if (ai) {
            GIcon *gi = g_app_info_get_icon(G_APP_INFO(ai));
            if (gi && G_IS_THEMED_ICON(gi))
                n->icon = g_strdup(g_themed_icon_get_names(G_THEMED_ICON(gi))[0]);
            g_object_unref(ai);
        }
        g_free(id);
    }
    n->timeout = n->urgency == 2 ? 0 : expire < 0 ? g_cfg.notify_timeout * 1000 : expire;
    g_variant_unref(acts);
    g_variant_unref(hints);

    if (!g_dnd || n->urgency == 2)
        popup_show(n);

    /* history cap: the oldest off-screen ones go */
    guint count = 0;
    for (GList *l = g_notifs, *next; l; l = next) {
        next = l->next;
        Notif *o = l->data;
        if (++count > NOTIF_HISTORY && !o->popup)
            notif_close(o, 1, TRUE);
    }
    if (!(g_cal && gtk_widget_get_visible(g_cal)))
        g_unseen = TRUE;
    history_refresh();
    clock_marks();
    DBG("notify %u: %s\n", n->id, n->summary);
    return n->id;
}

static void on_notif_call(GDBusConnection *c, const char *sender, const char *path,
                          const char *iface, const char *method, GVariant *p,
                          GDBusMethodInvocation *inv, gpointer u) {
    (void)c; (void)sender; (void)path; (void)iface; (void)u;
    if (!strcmp(method, "Notify")) {
        g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", notif_notify(p)));
    } else if (!strcmp(method, "GetCapabilities")) {
        const char *caps[] = { "body", "body-markup", "actions", "icon-static",
                               "persistence", NULL };
        g_dbus_method_invocation_return_value(inv,
            g_variant_new("(^as)", caps));
    } else if (!strcmp(method, "GetServerInformation")) {
        g_dbus_method_invocation_return_value(inv,
            g_variant_new("(ssss)", "cocon-panel", "SliTaz", "1.0", "1.2"));
    } else if (!strcmp(method, "CloseNotification")) {
        guint id;
        g_variant_get(p, "(u)", &id);
        Notif *n = notif_find(id);
        if (n) notif_close(n, 3, TRUE);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else
        g_dbus_method_invocation_return_error(inv, G_DBUS_ERROR,
            G_DBUS_ERROR_UNKNOWN_METHOD, "Unknown method %s", method);
}

static void on_notif_name(GDBusConnection *c, const char *name, gpointer u) {
    (void)c;
    DBG("%s: %s\n", name, u ? "owned" : "lost or queued");
}

static void notif_start(GApplication *app) {
    if (!g_cfg.notify_enabled) return;
    g_bus = g_application_get_dbus_connection(app);
    if (!g_bus) return;
    static const GDBusInterfaceVTable vt = { on_notif_call, NULL, NULL, { 0 } };
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(NOTIF_XML, NULL);
    if (!info) return;
    g_dbus_connection_register_object(g_bus, NOTIF_PATH, info->interfaces[0],
                                      &vt, NULL, NULL, NULL);
    g_dbus_node_info_unref(info);
    g_bus_own_name_on_connection(g_bus, NOTIF_IFACE, G_BUS_NAME_OWNER_FLAGS_NONE,
                                 (GBusNameAcquiredCallback)on_notif_name,
                                 (GBusNameLostCallback)on_notif_name,
                                 GINT_TO_POINTER(1), NULL);
}

/* --- history column of the clock popup --- */

static void on_hist_close(GtkButton *b, gpointer u) {
    (void)b;
    Notif *n = notif_find(GPOINTER_TO_UINT(u));
    if (n) notif_close(n, 2, TRUE);
}

static gboolean on_hist_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    Notif *n = notif_find(GPOINTER_TO_UINT(u));
    if (!n || e->type != GDK_BUTTON_PRESS || e->button != 1) return FALSE;
    if (notif_has_default(n)) {
        notif_action(n, "default");
        cal_hide();
    }
    return TRUE;
}

static void history_refresh(void) {
    if (!g_hist_list) return;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_hist_list));
    for (GList *l = kids; l; l = l->next)
        gtk_widget_destroy(l->data);
    g_list_free(kids);
    int count = 0;
    for (GList *l = g_notifs; l; l = l->next) {
        Notif *n = l->data;
        if (n->transient) continue;
        GtkWidget *ev = gtk_event_box_new();
        gtk_style_context_add_class(gtk_widget_get_style_context(ev), "hist-item");
        g_signal_connect(ev, "button-press-event", G_CALLBACK(on_hist_press),
                         GUINT_TO_POINTER(n->id));
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_container_set_border_width(GTK_CONTAINER(row), 10);
        GtkWidget *close = close_button();
        g_signal_connect(close, "clicked", G_CALLBACK(on_hist_close), GUINT_TO_POINTER(n->id));
        gtk_box_pack_start(GTK_BOX(row), notif_icon(n, 32), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), notif_text(n, TRUE, 2, close), TRUE, TRUE, 0);
        gtk_container_add(GTK_CONTAINER(ev), row);
        gtk_box_pack_start(GTK_BOX(g_hist_list), ev, FALSE, FALSE, 0);
        count++;
    }
    gtk_widget_show_all(g_hist_list);
    gtk_widget_set_visible(g_hist_empty, count == 0);
    gtk_widget_set_sensitive(g_hist_clear, count > 0);
}

static void on_hist_clear(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    GList *all = g_list_copy(g_notifs);
    for (GList *l = all; l; l = l->next)
        notif_close(l->data, 2, TRUE);
    g_list_free(all);
}

static void on_dnd(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps; (void)u;
    g_dnd = gtk_switch_get_active(GTK_SWITCH(o));
    if (g_dnd) {                                 /* silence what is on screen */
        GList *on = g_list_copy(g_popups);
        for (GList *l = on; l; l = l->next)
            if (((Notif *)l->data)->urgency < 2) popup_close(l->data);
        g_list_free(on);
    }
    clock_marks();
}

static GtkWidget *notif_column(void) {
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_size_request(v, 340, -1);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *title = gtk_label_new(_("Notifications"));
    gtk_label_set_xalign(GTK_LABEL(title), 0.0);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "cal-title");
    g_hist_clear = gtk_button_new_with_label(_("Clear"));
    gtk_button_set_relief(GTK_BUTTON(g_hist_clear), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(g_hist_clear, FALSE);
    g_signal_connect(g_hist_clear, "clicked", G_CALLBACK(on_hist_clear), NULL);
    gtk_box_pack_start(GTK_BOX(head), title, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(head), g_hist_clear, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), head, FALSE, FALSE, 0);

    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), 300);
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_hist_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    g_hist_empty = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_valign(g_hist_empty, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(g_hist_empty, TRUE);
    GtkWidget *ei = gtk_image_new_from_icon_name("preferences-system-notifications-symbolic",
                                                 GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(ei), 48);
    GtkWidget *el = gtk_label_new(_("No notifications"));
    gtk_style_context_add_class(gtk_widget_get_style_context(ei), "hist-empty");
    gtk_style_context_add_class(gtk_widget_get_style_context(el), "hist-empty");
    gtk_box_pack_start(GTK_BOX(g_hist_empty), ei, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(g_hist_empty), el, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(inner), g_hist_list, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(inner), g_hist_empty, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(sw), inner);
    gtk_box_pack_start(GTK_BOX(v), sw, TRUE, TRUE, 0);

    GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *dl = gtk_label_new(_("Do Not Disturb"));
    gtk_label_set_xalign(GTK_LABEL(dl), 0.0);
    GtkWidget *sw2 = gtk_switch_new();
    gtk_widget_set_can_focus(sw2, FALSE);
    gtk_switch_set_active(GTK_SWITCH(sw2), g_dnd);
    g_signal_connect(sw2, "notify::active", G_CALLBACK(on_dnd), NULL);
    gtk_box_pack_start(GTK_BOX(foot), dl, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(foot), sw2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), foot, FALSE, FALSE, 0);
    return v;
}

/* clock marks: Do Not Disturb icon on the left, unseen dot on the right;
 * centered, always allocated (opacity only) so the clock never moves;
 * on the right, hidden when off: no empty space around the time */
static void clock_marks(void) {
    gboolean any = FALSE;
    for (GList *l = g_notifs; l && !any; l = l->next)
        if (!((Notif *)l->data)->transient) any = TRUE;
    for (int p = 0; p < g_npanels; p++) {
        if (!g_panels[p].dnd_img) continue;
        gboolean dnd = g_dnd, dot = g_unseen && any;
        gtk_widget_set_visible(g_panels[p].dnd_img, dnd || !g_cfg.clock_right);
        gtk_widget_set_visible(g_panels[p].dot, dot || !g_cfg.clock_right);
        gtk_widget_set_opacity(g_panels[p].dnd_img, dnd ? 1.0 : 0.0);
        gtk_widget_set_opacity(g_panels[p].dot, dot ? 1.0 : 0.0);
    }
}

static gboolean on_dot_draw(GtkWidget *w, cairo_t *cr, gpointer u) {
    (void)u;
    int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    gdk_cairo_set_source_rgba(cr, &g_accent);
    cairo_arc(cr, W / 2.0, H / 2.0, 3.5, 0, 2 * G_PI);
    cairo_fill(cr);
    return TRUE;
}

/* ---------- calendar popup ---------- */

static GtkWidget *g_cal, *g_cal_wday, *g_cal_date, *g_cal_title, *g_cal_grid;
static int g_cal_y, g_cal_m;          /* month shown */
static gint64 g_cal_hidden_at;        /* monotonic, to ignore the closing click */

/* locale first day of the week, 0 = Sunday (same rule as GtkCalendar) */
static int first_weekday(void) {
    union { unsigned int word; char *string; } origin;
    origin.string = nl_langinfo(_NL_TIME_WEEK_1STDAY);
    int base = origin.word == 19971130 ? 0 : 1;
    int fw = *nl_langinfo(_NL_TIME_FIRST_WEEKDAY);
    return (base + fw - 1 + 7) % 7;
}

static GtkWidget *cal_cell(const char *text, const char *cls, const char *cls2) {
    GtkWidget *l = gtk_label_new(text);
    GtkStyleContext *c = gtk_widget_get_style_context(l);
    gtk_style_context_add_class(c, cls);
    if (cls2) gtk_style_context_add_class(c, cls2);
    return l;
}

static void cal_fill(void) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_cal_grid));
    for (GList *l = kids; l; l = l->next)
        gtk_widget_destroy(l->data);
    g_list_free(kids);

    GDateTime *now = g_date_time_new_now_local();
    int ty, tm, td;
    g_date_time_get_ymd(now, &ty, &tm, &td);
    GDateTime *first = g_date_time_new_local(g_cal_y, g_cal_m, 1, 12, 0, 0);
    /* TRANSLATORS: calendar month header, strftime format (order of month, year). xgettext:no-c-format */
    char *title = tfmt(first, _("%B %Y"));
    gtk_label_set_text(GTK_LABEL(g_cal_title), title);
    g_free(title);

    int fw = first_weekday();
    int dow = g_date_time_get_day_of_week(first) % 7;      /* 0 = Sunday */
    GDateTime *start = g_date_time_add_days(first, -((dow - fw + 7) % 7));
    int col0 = g_cfg.weeks ? 1 : 0;

    for (int c = 0; c < 7; c++) {
        GDateTime *d = g_date_time_add_days(start, c);
        char *a = tfmt(d, "%a");
        char *dot = a ? strchr(a, '.') : NULL;
        if (dot) *dot = '\0';
        char buf[32];
        g_utf8_strncpy(buf, a ? a : "", 3);
        gtk_grid_attach(GTK_GRID(g_cal_grid), cal_cell(buf, "wday", NULL), col0 + c, 0, 1, 1);
        g_free(a);
        g_date_time_unref(d);
    }
    for (int r = 0; r < 6; r++) {
        if (g_cfg.weeks) {
            GDateTime *mon = g_date_time_add_days(start, r * 7 + (1 - fw + 7) % 7);
            char *w = g_strdup_printf("%d", g_date_time_get_week_of_year(mon));
            gtk_grid_attach(GTK_GRID(g_cal_grid), cal_cell(w, "week", NULL), 0, r + 1, 1, 1);
            g_free(w);
            g_date_time_unref(mon);
        }
        for (int c = 0; c < 7; c++) {
            GDateTime *d = g_date_time_add_days(start, r * 7 + c);
            int y, m, dd;
            g_date_time_get_ymd(d, &y, &m, &dd);
            char num[4];
            g_snprintf(num, sizeof num, "%d", dd);
            const char *extra = (y == ty && m == tm && dd == td) ? "today"
                              : (m != g_cal_m) ? "other" : NULL;
            gtk_grid_attach(GTK_GRID(g_cal_grid), cal_cell(num, "day", extra),
                            col0 + c, r + 1, 1, 1);
            g_date_time_unref(d);
        }
    }
    gtk_widget_show_all(g_cal_grid);
    g_date_time_unref(start);
    g_date_time_unref(first);
    g_date_time_unref(now);
}

static void cal_today(void) {
    GDateTime *now = g_date_time_new_now_local();
    int d;
    g_date_time_get_ymd(now, &g_cal_y, &g_cal_m, &d);
    char *wd = tfmt(now, "%A");
    /* TRANSLATORS: calendar date, strftime format (order of day, month, year). xgettext:no-c-format */
    char *dt = tfmt(now, _("%-d %B %Y"));
    gtk_label_set_text(GTK_LABEL(g_cal_wday), wd);
    gtk_label_set_text(GTK_LABEL(g_cal_date), dt);
    g_free(wd);
    g_free(dt);
    g_date_time_unref(now);
    cal_fill();
}

static void cal_shift(int delta) {
    g_cal_m += delta;
    while (g_cal_m < 1) { g_cal_m += 12; g_cal_y--; }
    while (g_cal_m > 12) { g_cal_m -= 12; g_cal_y++; }
    cal_fill();
}

static void on_cal_prev(GtkButton *b, gpointer u) { (void)b; (void)u; cal_shift(-1); }
static void on_cal_next(GtkButton *b, gpointer u) { (void)b; (void)u; cal_shift(1); }
static void on_cal_title(GtkButton *b, gpointer u) { (void)b; (void)u; cal_today(); }

static gboolean on_cal_scroll(GtkWidget *w, GdkEventScroll *e, gpointer u) {
    (void)w; (void)u;
    static double acc;
    if (e->direction == GDK_SCROLL_UP) cal_shift(-1);
    else if (e->direction == GDK_SCROLL_DOWN) cal_shift(1);
    else if (e->direction == GDK_SCROLL_SMOOTH) {
        acc += e->delta_y;
        if (acc <= -1.0) { cal_shift(-1); acc = 0; }
        else if (acc >= 1.0) { cal_shift(1); acc = 0; }
    }
    return TRUE;
}

static void cal_hide(void) {
    if (g_cal && gtk_widget_get_visible(g_cal)) {
        gtk_widget_hide(g_cal);
        g_cal_hidden_at = g_get_monotonic_time();
    }
}

static gboolean cal_focus_out_idle(gpointer u) {
    (void)u;
    if (g_cal && !gtk_window_is_active(GTK_WINDOW(g_cal)))
        cal_hide();
    return G_SOURCE_REMOVE;
}

static gboolean on_cal_focus_out(GtkWidget *w, GdkEventFocus *e, gpointer u) {
    (void)w; (void)e; (void)u;
    g_idle_add(cal_focus_out_idle, NULL);
    return FALSE;
}

static gboolean on_cal_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w; (void)u;
    if (e->keyval == GDK_KEY_Escape) { cal_hide(); return TRUE; }
    if (e->keyval == GDK_KEY_Page_Up || e->keyval == GDK_KEY_Left) { cal_shift(-1); return TRUE; }
    if (e->keyval == GDK_KEY_Page_Down || e->keyval == GDK_KEY_Right) { cal_shift(1); return TRUE; }
    if (e->keyval == GDK_KEY_Home) { cal_today(); return TRUE; }
    return FALSE;
}

static GtkWidget *flat_button(const char *icon) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(b, FALSE);
    return b;
}

/* ---------- rounded corners ---------- */

/* The calendar and the notification popups follow the Openbox rounded
 * corners (cornerRadius in rc.xml, the cocon-prefs Windows switch). The
 * popups are not managed by Openbox and its 4 px cut of the calendar
 * frame sliced the 1 px border: both are shaped here (X Shape, no
 * compositor needed) and the CSS border follows the same radius. */
static int g_radius;
static gboolean theme_css(gpointer u);

static int corner_radius(void) {
    char *p = g_build_filename(g_get_user_config_dir(), "openbox", "rc.xml", NULL);
    char *t = NULL;
    if (!g_file_get_contents(p, &t, NULL, NULL))
        g_file_get_contents("/etc/xdg/openbox/rc.xml", &t, NULL, NULL);
    g_free(p);
    int r = 0;
    char *s = t ? strstr(t, "<cornerRadius") : NULL;
    if (s && (s = strchr(s, '>'))) r = atoi(s + 1);
    g_free(t);
    /* a little rounder than the frame cut: the border has to curve */
    return r > 0 ? CLAMP(r * 2, 6, 16) : 0;
}

/* radius changed (prefs switch): new CSS, then the shapes follow */
static void corner_check(void) {
    int r = corner_radius();
    if (r != g_radius) {
        g_radius = r;
        theme_css(NULL);
    }
}

static void round_shape(GtkWidget *w, GdkRectangle *al, gpointer u) {
    (void)u;
    GdkWindow *win = gtk_widget_get_window(w);
    if (!win) return;
    int W = al->width, H = al->height, r = MIN(g_radius, MIN(W, H) / 2);
    if (r <= 0) {
        gdk_window_shape_combine_region(win, NULL, 0, 0);
        return;
    }
    cairo_region_t *rg = cairo_region_create();
    cairo_rectangle_int_t mid = { 0, r, W, H - 2 * r };
    cairo_region_union_rectangle(rg, &mid);
    for (int y = 0; y < r; y++) {
        double dy = r - y - 0.5;
        int dx = (int)(r - sqrt((double)r * r - dy * dy) + 0.5);
        cairo_rectangle_int_t top = { dx, y, W - 2 * dx, 1 };
        cairo_rectangle_int_t bot = { dx, H - 1 - y, W - 2 * dx, 1 };
        cairo_region_union_rectangle(rg, &top);
        cairo_region_union_rectangle(rg, &bot);
    }
    gdk_window_shape_combine_region(win, rg, 0, 0);
    cairo_region_destroy(rg);
}

static void round_realized(GtkWidget *w, gpointer u) {
    GtkAllocation al;
    gtk_widget_get_allocation(w, &al);
    round_shape(w, &al, u);
}

static void round_window(GtkWidget *w) {
    g_signal_connect(w, "size-allocate", G_CALLBACK(round_shape), NULL);
    g_signal_connect(w, "realize", G_CALLBACK(round_realized), NULL);
}

static void cal_build(void) {
    g_cal = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(g_cal, "cocon-panel-cal");
    gtk_window_set_title(GTK_WINDOW(g_cal), "Cocon Calendar");
    gtk_window_set_decorated(GTK_WINDOW(g_cal), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(g_cal), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(g_cal), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(g_cal), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(g_cal), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(g_cal), GDK_WINDOW_TYPE_HINT_NORMAL);
    gtk_widget_add_events(g_cal, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(g_cal, "focus-out-event", G_CALLBACK(on_cal_focus_out), NULL);
    g_signal_connect(g_cal, "key-press-event", G_CALLBACK(on_cal_key), NULL);
    g_signal_connect(g_cal, "scroll-event", G_CALLBACK(on_cal_scroll), NULL);
    g_signal_connect(g_cal, "delete-event", G_CALLBACK(gtk_widget_hide_on_delete), NULL);
    round_window(g_cal);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(box), 16);
    g_cal_wday = gtk_label_new("");
    g_cal_date = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_cal_wday), 0.0);
    gtk_label_set_xalign(GTK_LABEL(g_cal_date), 0.0);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_cal_wday), "cal-wday");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_cal_date), "cal-date");
    gtk_box_pack_start(GTK_BOX(box), g_cal_wday, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_cal_date, FALSE, FALSE, 0);

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_margin_top(head, 12);
    GtkWidget *prev = flat_button("go-previous-symbolic");
    GtkWidget *next = flat_button("go-next-symbolic");
    GtkWidget *tb = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(tb), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(tb, FALSE);
    gtk_widget_set_tooltip_text(tb, _("Today"));
    g_cal_title = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_cal_title), "cal-title");
    gtk_container_add(GTK_CONTAINER(tb), g_cal_title);
    g_signal_connect(prev, "clicked", G_CALLBACK(on_cal_prev), NULL);
    g_signal_connect(next, "clicked", G_CALLBACK(on_cal_next), NULL);
    g_signal_connect(tb, "clicked", G_CALLBACK(on_cal_title), NULL);
    gtk_box_pack_start(GTK_BOX(head), prev, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), tb, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(head), next, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), head, FALSE, FALSE, 0);

    g_cal_grid = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(g_cal_grid), TRUE);
    gtk_grid_set_row_spacing(GTK_GRID(g_cal_grid), 2);
    gtk_grid_set_column_spacing(GTK_GRID(g_cal_grid), 2);
    gtk_box_pack_start(GTK_BOX(box), g_cal_grid, FALSE, FALSE, 0);

    /* notifications on the left, calendar on the right */
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 20);
    gtk_container_set_border_width(GTK_CONTAINER(outer), 16);
    gtk_container_set_border_width(GTK_CONTAINER(box), 0);
    if (g_cfg.notify_enabled) {
        gtk_box_pack_start(GTK_BOX(outer), notif_column(), TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(outer), gtk_separator_new(GTK_ORIENTATION_VERTICAL),
                           FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(outer), box, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(g_cal), outer);
    gtk_widget_show_all(outer);
    history_refresh();
}

static void cal_show(Panel *p) {
    corner_check();
    if (!g_cal) cal_build();
    cal_today();
    g_unseen = FALSE;
    clock_marks();
    /* the popups would cover the calendar: to the history, critical stay */
    GList *on = g_list_copy(g_popups);
    for (GList *l = on; l; l = l->next)
        if (((Notif *)l->data)->urgency < 2) notif_close(l->data, 1, FALSE);
    g_list_free(on);
    GtkRequisition req;
    gtk_widget_get_preferred_size(g_cal, NULL, &req);
    gtk_window_resize(GTK_WINDOW(g_cal), 1, 1);
    /* under the clock (above it on a bottom panel), kept on the monitor */
    int cx = 0, cy;
    gtk_widget_translate_coordinates(p->clock, p->win, 0, 0, &cx, &cy);
    int x = p->geo.x + cx + gtk_widget_get_allocated_width(p->clock) / 2 - req.width / 2;
    x = CLAMP(x, p->geo.x + EDGE_PX, p->geo.x + p->geo.width - req.width - EDGE_PX);
    int y = popup_y(&p->geo, g_cfg.height, req.height, 4, g_cfg.bottom);
    gtk_window_move(GTK_WINDOW(g_cal), x, y);
    gtk_widget_show(g_cal);
    gtk_window_present_with_time(GTK_WINDOW(g_cal), gtk_get_current_event_time());
}

static void on_clock_clicked(GtkButton *b, gpointer u) {
    (void)b;
    if (g_cal && gtk_widget_get_visible(g_cal)) { cal_hide(); return; }
    /* this very click took the focus away and closed it: stay closed */
    if (g_get_monotonic_time() - g_cal_hidden_at < 300 * 1000) return;
    cal_show(u);
}

/* ---------- panels ---------- */

static void spawn(const char *cmd) {
    GError *e = NULL;
    if (!g_spawn_command_line_async(cmd, &e)) {
        g_printerr("cocon-panel: %s: %s\n", cmd, e->message);
        g_error_free(e);
    }
}

static void on_dash(GtkButton *b, gpointer u) { (void)b; (void)u; spawn("cocon-dash --toggle"); }

static void on_updates_clicked(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    char *su = g_find_program_in_path("cocon-su");
    spawn(su ? "cocon-su spk-gui" : "tazbox su spk-gui");
    g_free(su);
}

static void on_updates_changed(GFileMonitor *m, GFile *f, GFile *o,
                               GFileMonitorEvent ev, gpointer u) {
    (void)m; (void)f; (void)o; (void)u;
    if (ev == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
        ev == G_FILE_MONITOR_EVENT_CHANGED ||
        ev == G_FILE_MONITOR_EVENT_CREATED ||
        ev == G_FILE_MONITOR_EVENT_DELETED ||
        ev == G_FILE_MONITOR_EVENT_MOVED_IN)
        updates_refresh();
}

static void updates_watch(void) {
    GFile *f = g_file_new_for_path(PKGS_UP);
    g_upd_mon = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (g_upd_mon)
        g_signal_connect(g_upd_mon, "changed", G_CALLBACK(on_updates_changed), NULL);
    g_object_unref(f);
}

static gboolean on_start_scroll(GtkWidget *w, GdkEventScroll *e, gpointer u) {
    (void)w; (void)u;
    static double acc;
    int step = 0;
    if (e->direction == GDK_SCROLL_UP) step = -1;
    else if (e->direction == GDK_SCROLL_DOWN) step = 1;
    else if (e->direction == GDK_SCROLL_SMOOTH) {
        acc += e->delta_y;
        if (acc <= -1.0) { step = -1; acc = 0; }
        else if (acc >= 1.0) { step = 1; acc = 0; }
    }
    if (step && g_ndesks > 1)
        desk_switch((g_cur_desk + g_ndesks + step) % g_ndesks);
    return TRUE;
}

/* ---------- status: network, bluetooth, sound, battery ---------- */

/* One button, click opens cocon-ctrl under it. Network, battery and
 * bluetooth: sysfs/proc reads every POLL_S seconds, no fork. Sound:
 * PulseAudio events when it runs (pactl, like cocon-ctrl), else ALSA mixer
 * events (no polling); scroll changes the volume, middle click mutes. */

typedef struct {
    char     iface[IF_NAMESIZE + 1];   /* default route, "" = offline */
    gboolean wireless;
    int      quality;                  /* 0-100, wireless only */
    gboolean bt;                       /* adapter powered (bluetoothd up) */
    gboolean bat;                      /* a system battery exists */
    int      bat_pct;
    gboolean bat_charging, bat_full;
    gboolean snd;                      /* a mixer element is open */
    int      vol;                      /* 0-100 */
    gboolean muted;
} StatusInfo;

static StatusInfo g_st;
static guint  g_status_id, g_snd_retry_id;
static snd_mixer_t      *g_mix;
static snd_mixer_elem_t *g_mix_elem;
static guint  g_mix_watch[8];
static int    g_mix_nwatch;

static char *read_line(const char *path) {
    char *s = NULL;
    if (!g_file_get_contents(path, &s, NULL, NULL)) return NULL;
    return g_strstrip(s);
}

/* lowest-metric default route that is up */
static void net_read(StatusInfo *s) {
    s->iface[0] = '\0';
    s->wireless = FALSE;
    s->quality = 0;
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return;
    char line[256], name[64];
    unsigned long dest, gw;
    unsigned int flags;
    int metric, best = G_MAXINT;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%63s %lx %lx %x %*d %*d %d", name, &dest, &gw, &flags, &metric) == 5
            && dest == 0 && (flags & 1) && metric < best && strlen(name) <= IF_NAMESIZE) {
            best = metric;
            g_strlcpy(s->iface, name, sizeof s->iface);
        }
    }
    fclose(f);
    if (!s->iface[0]) return;

    char *w = g_strdup_printf("/sys/class/net/%s/wireless", s->iface);
    char *p = g_strdup_printf("/sys/class/net/%s/phy80211", s->iface);
    s->wireless = g_file_test(w, G_FILE_TEST_EXISTS) || g_file_test(p, G_FILE_TEST_EXISTS);
    g_free(w);
    g_free(p);
    if (!s->wireless) return;

    /* /proc/net/wireless: " wlan0: 0000   50.  -60.  -256 ..." (link 0-70) */
    f = fopen("/proc/net/wireless", "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *c = strchr(line, ':');
        if (!c) continue;
        *c = '\0';
        if (strcmp(g_strstrip(line), s->iface)) continue;
        float q = 0;
        if (sscanf(c + 1, "%*x %f", &q) == 1)
            s->quality = CLAMP((int)(q * 100 / 70), 0, 100);
    }
    fclose(f);
}

/* first system battery (scope Device = mouse, keyboard: skipped) */
static void bat_read(StatusInfo *s) {
    s->bat = FALSE;
    GDir *d = g_dir_open("/sys/class/power_supply", 0, NULL);
    if (!d) return;
    const char *n;
    while (!s->bat && (n = g_dir_read_name(d))) {
        char *base = g_build_filename("/sys/class/power_supply", n, NULL);
        char *path = g_build_filename(base, "type", NULL);
        char *type = read_line(path);
        g_free(path);
        path = g_build_filename(base, "scope", NULL);
        char *scope = read_line(path);
        g_free(path);
        if (type && !strcmp(type, "Battery") && !(scope && !strcmp(scope, "Device"))) {
            path = g_build_filename(base, "capacity", NULL);
            char *cap = read_line(path);
            g_free(path);
            path = g_build_filename(base, "status", NULL);
            char *st = read_line(path);
            g_free(path);
            if (cap) {
                s->bat = TRUE;
                s->bat_pct = CLAMP(atoi(cap), 0, 100);
                s->bat_charging = st && !strcmp(st, "Charging");
                s->bat_full = st && !strcmp(st, "Full");
            }
            g_free(cap);
            g_free(st);
        }
        g_free(type);
        g_free(scope);
        g_free(base);
    }
    g_dir_close(d);
    /* COCON_PANEL_TEST_BAT=PCT[c]: fake level, "c" = charging (tests) */
    const char *t = getenv("COCON_PANEL_TEST_BAT");
    if (t && *t) {
        s->bat = TRUE;
        s->bat_pct = CLAMP(atoi(t), 0, 100);
        s->bat_charging = strchr(t, 'c') != NULL;
        s->bat_full = FALSE;
    }
}

static gboolean proc_running(const char *comm) {
    GDir *d = g_dir_open("/proc", 0, NULL);
    if (!d) return FALSE;
    gboolean found = FALSE;
    const char *n;
    while (!found && (n = g_dir_read_name(d))) {
        if (!g_ascii_isdigit(*n)) continue;
        char path[64], *c;
        g_snprintf(path, sizeof path, "/proc/%s/comm", n);
        if ((c = read_line(path))) {
            found = !strcmp(c, comm);
            g_free(c);
        }
    }
    g_dir_close(d);
    return found;
}

/* same rule as trame: an adapter, not rfkill-blocked, bluetoothd running
 * ('trame bluetooth power off' stops the daemon) */
static void bt_read(StatusInfo *s) {
    s->bt = FALSE;
    GDir *d = g_dir_open("/sys/class/bluetooth", 0, NULL);
    if (!d) return;
    gboolean hci = FALSE;
    const char *n;
    while ((n = g_dir_read_name(d)))
        if (g_str_has_prefix(n, "hci") && !strchr(n, ':')) hci = TRUE;
    g_dir_close(d);
    if (!hci) return;
    d = g_dir_open("/sys/class/rfkill", 0, NULL);
    if (d) {
        while ((n = g_dir_read_name(d))) {
            char *b = g_build_filename("/sys/class/rfkill", n, NULL);
            char *tp = g_build_filename(b, "type", NULL), *t = read_line(tp);
            if (t && !strcmp(t, "bluetooth")) {
                char *sp = g_build_filename(b, "soft", NULL), *hp = g_build_filename(b, "hard", NULL);
                char *sv = read_line(sp), *hv = read_line(hp);
                if ((sv && atoi(sv)) || (hv && atoi(hv))) hci = FALSE;
                g_free(sp); g_free(hp); g_free(sv); g_free(hv);
            }
            g_free(t); g_free(tp); g_free(b);
        }
        g_dir_close(d);
    }
    s->bt = hci && proc_running("bluetoothd");
}

/* --- sound: PulseAudio when it runs, else ALSA mixer on "default" ---
 *
 * PulseAudio keeps its own mute: a mute on the card mixer reaches it, the
 * unmute does not, and cocon-ctrl (pactl) then still shows "Muted". So
 * with PulseAudio the panel goes through pactl too: 'pactl subscribe'
 * runs for the session and the state is read again (pactl info + list
 * sinks, as cocon-ctrl does: pactl 13 has no get-sink-mute) on each sink
 * or server event. */

static GPid     g_pa_pid;
static gboolean g_pa_ok;           /* g_pa_vol/g_pa_mute hold the sink state */
static int      g_pa_vol;
static gboolean g_pa_mute;
static guint    g_pa_read_id;

static void status_apply(void);

static char *pa_capture(const char *a1, const char *a2) {
    const char *argv[] = { "pactl", a1, a2, NULL };
    char *out = NULL;
    int st = 1;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &out, NULL, &st, NULL) || st != 0) {
        g_free(out);
        return NULL;
    }
    return out;
}

/* default sink volume and mute; FALSE without PulseAudio or sound card */
static gboolean pa_read(void) {
    char *info = pa_capture("info", NULL);
    if (!info) return FALSE;
    char sink[256] = "";
    const char *ds = strstr(info, "Default Sink: ");
    if (ds) sscanf(ds + 14, "%255[^\n]", sink);
    g_free(info);
    if (!sink[0] || !strcmp(sink, "auto_null")) return FALSE;
    char *list = pa_capture("list", "sinks");
    if (!list) return FALSE;
    gboolean in = FALSE, ok = FALSE;
    char **lines = g_strsplit(list, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        const char *l = lines[i];
        if (!strncmp(l, "Sink #", 6)) in = FALSE;
        else if (!strncmp(l, "\tName: ", 7)) in = !strcmp(l + 7, sink);
        else if (in && !strncmp(l, "\tMute: ", 7)) g_pa_mute = strstr(l, "yes") != NULL;
        else if (in && !strncmp(l, "\tVolume: ", 9)) {
            const char *pc = strchr(l, '%'), *b = pc;
            while (b && b > l && g_ascii_isdigit(b[-1])) b--;
            if (b && b < pc) { g_pa_vol = atoi(b); ok = TRUE; }
        }
    }
    g_strfreev(lines);
    g_free(list);
    return ok;
}

static gboolean pa_refresh(gpointer u) {
    (void)u;
    g_pa_read_id = 0;
    g_pa_ok = g_pa_pid && pa_read();
    DBG("sound: PulseAudio %d%%%s\n", g_pa_vol, g_pa_mute ? " muted" : "");
    status_apply();
    return G_SOURCE_REMOVE;
}

/* one line per event: "Event 'change' on sink #0" (not "sink-input") */
static gboolean on_pa_line(GIOChannel *ch, GIOCondition c, gpointer u) {
    (void)u;
    char *line = NULL;
    while ((c & G_IO_IN)
           && g_io_channel_read_line(ch, &line, NULL, NULL, NULL) == G_IO_STATUS_NORMAL) {
        if ((strstr(line, " on sink #") || strstr(line, " on server")) && !g_pa_read_id)
            g_pa_read_id = g_timeout_add(100, pa_refresh, NULL);
        g_free(line);
        if (!(g_io_channel_get_buffer_condition(ch) & G_IO_IN)) break;
    }
    if (c & (G_IO_HUP | G_IO_ERR)) return G_SOURCE_REMOVE;
    return G_SOURCE_CONTINUE;
}

static void on_pa_exit(GPid pid, gint st, gpointer u) {
    (void)st; (void)u;
    g_spawn_close_pid(pid);
    DBG("sound: PulseAudio gone, back to ALSA\n");
    g_pa_pid = 0;
    g_pa_ok = FALSE;
    status_apply();
}

/* pactl subscribe dies with the panel */
static void pa_child_setup(gpointer u) { (void)u; prctl(PR_SET_PDEATHSIG, SIGTERM); }

static void pa_start(void) {
    if (g_pa_pid || !pa_read()) return;
    const char *argv[] = { "pactl", "subscribe", NULL };
    int out = -1;
    if (!g_spawn_async_with_pipes(NULL, (char **)argv, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDERR_TO_DEV_NULL,
            pa_child_setup, NULL, &g_pa_pid, NULL, &out, NULL, NULL))
        return;
    GIOChannel *ch = g_io_channel_unix_new(out);
    g_io_channel_set_close_on_unref(ch, TRUE);
    g_io_add_watch(ch, G_IO_IN | G_IO_HUP | G_IO_ERR, on_pa_line, NULL);
    g_io_channel_unref(ch);
    g_child_watch_add(g_pa_pid, on_pa_exit, NULL);
    g_pa_ok = TRUE;
    DBG("sound: PulseAudio\n");
}

static void snd_read(StatusInfo *s) {
    if (g_pa_ok) {
        s->snd = TRUE;
        s->vol = g_pa_vol;
        s->muted = g_pa_mute || g_pa_vol == 0;
        return;
    }
    s->snd = g_mix_elem != NULL;
    if (!s->snd) return;
    long min = 0, max = 0, v = 0;
    snd_mixer_selem_get_playback_volume_range(g_mix_elem, &min, &max);
    snd_mixer_selem_get_playback_volume(g_mix_elem, SND_MIXER_SCHN_FRONT_LEFT, &v);
    s->vol = max > min ? (int)((v - min) * 100 + (max - min) / 2) / (max - min) : 0;
    int sw = 1;
    if (snd_mixer_selem_has_playback_switch(g_mix_elem))
        snd_mixer_selem_get_playback_switch(g_mix_elem, SND_MIXER_SCHN_FRONT_LEFT, &sw);
    s->muted = !sw || s->vol == 0;
}

static gboolean snd_open(gpointer u);

static void snd_close(void) {
    for (int i = 0; i < g_mix_nwatch; i++)
        if (g_mix_watch[i]) g_source_remove(g_mix_watch[i]);
    g_mix_nwatch = 0;
    if (g_mix) snd_mixer_close(g_mix);
    g_mix = NULL;
    g_mix_elem = NULL;
}

static gboolean snd_reset(gpointer u) {
    (void)u;
    snd_close();
    status_apply();
    if (!g_snd_retry_id)
        g_snd_retry_id = g_timeout_add_seconds(5, snd_open, NULL);
    return G_SOURCE_REMOVE;
}

static gboolean on_mix_event(gint fd, GIOCondition c, gpointer u) {
    (void)fd;
    if (c & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) {
        g_mix_watch[GPOINTER_TO_INT(u)] = 0;     /* removed by returning FALSE */
        g_idle_add(snd_reset, NULL);
        return G_SOURCE_REMOVE;
    }
    snd_mixer_handle_events(g_mix);
    status_apply();
    return G_SOURCE_CONTINUE;
}

/* control from cocon-ctrl ([sound] control= in ctrl.conf), Master, PCM,
 * else the first element with a playback volume */
static snd_mixer_elem_t *snd_pick(void) {
    char *conf = g_build_filename(g_get_user_config_dir(), "cocon", "ctrl.conf", NULL);
    GKeyFile *kf = g_key_file_new();
    char *want = NULL;
    if (g_key_file_load_from_file(kf, conf, G_KEY_FILE_NONE, NULL))
        want = g_key_file_get_string(kf, "sound", "control", NULL);
    g_key_file_free(kf);
    g_free(conf);
    const char *names[] = { want, "Master", "PCM" };
    snd_mixer_elem_t *e = NULL;
    for (int i = 0; i < 3 && !e; i++) {
        if (!names[i] || !*names[i]) continue;
        snd_mixer_selem_id_t *sid;
        snd_mixer_selem_id_alloca(&sid);
        snd_mixer_selem_id_set_name(sid, names[i]);
        e = snd_mixer_find_selem(g_mix, sid);
        if (e && !snd_mixer_selem_has_playback_volume(e)) e = NULL;
    }
    g_free(want);
    for (snd_mixer_elem_t *x = snd_mixer_first_elem(g_mix); x && !e; x = snd_mixer_elem_next(x))
        if (snd_mixer_selem_has_playback_volume(x)) e = x;
    return e;
}

static gboolean snd_open(gpointer u) {
    (void)u;
    g_snd_retry_id = 0;
    snd_close();
    if (snd_mixer_open(&g_mix, 0) < 0) { g_mix = NULL; return snd_reset(NULL); }
    if (snd_mixer_attach(g_mix, "default") < 0 || snd_mixer_selem_register(g_mix, NULL, NULL) < 0
        || snd_mixer_load(g_mix) < 0 || !(g_mix_elem = snd_pick()))
        return snd_reset(NULL);
    struct pollfd pf[8];
    int n = snd_mixer_poll_descriptors(g_mix, pf, 8);
    for (int i = 0; i < n; i++)
        g_mix_watch[g_mix_nwatch++] = g_unix_fd_add(pf[i].fd,
            G_IO_IN | G_IO_ERR | G_IO_HUP, on_mix_event, GINT_TO_POINTER(i));
    DBG("sound: %s\n", snd_mixer_selem_get_name(g_mix_elem));
    status_apply();
    return G_SOURCE_REMOVE;
}

static gboolean snd_ok(void) { return g_pa_ok || g_mix_elem; }

static void snd_set(int vol, int unmute) {
    if (g_pa_ok) {
        vol = CLAMP(vol, 0, 100);
        char *cmd = unmute < 0
            ? g_strdup_printf("pactl set-sink-volume @DEFAULT_SINK@ %d%%", vol)
            : g_strdup_printf("sh -c 'pactl set-sink-mute @DEFAULT_SINK@ %d; "
                              "pactl set-sink-volume @DEFAULT_SINK@ %d%%'", !unmute, vol);
        spawn(cmd);
        g_free(cmd);
        g_pa_vol = vol;                          /* the sink event confirms */
        if (unmute >= 0) g_pa_mute = !unmute;
        status_apply();
        return;
    }
    if (!g_mix_elem) return;
    long min = 0, max = 0;
    snd_mixer_selem_get_playback_volume_range(g_mix_elem, &min, &max);
    vol = CLAMP(vol, 0, 100);
    snd_mixer_selem_set_playback_volume_all(g_mix_elem, min + ((max - min) * vol + 50) / 100);
    if (unmute >= 0 && snd_mixer_selem_has_playback_switch(g_mix_elem))
        snd_mixer_selem_set_playback_switch_all(g_mix_elem, unmute);
    status_apply();
}

/* --- icons, tooltip, actions --- */

static const char *net_icon(const StatusInfo *s) {
    if (!s->iface[0]) return "network-offline-symbolic";
    if (!s->wireless) return "network-wired-symbolic";
    if (s->quality < 10) return "network-wireless-signal-none-symbolic";
    if (s->quality < 35) return "network-wireless-signal-weak-symbolic";
    if (s->quality < 60) return "network-wireless-signal-ok-symbolic";
    if (s->quality < 80) return "network-wireless-signal-good-symbolic";
    return "network-wireless-signal-excellent-symbolic";
}

static const char *vol_icon(const StatusInfo *s) {
    if (s->muted) return "audio-volume-muted-symbolic";
    if (s->vol < 34) return "audio-volume-low-symbolic";
    if (s->vol < 67) return "audio-volume-medium-symbolic";
    return "audio-volume-high-symbolic";
}

static void set_icon_px(GtkWidget *img, const char *name, int px) {
    const char *cur = NULL;
    gtk_image_get_icon_name(GTK_IMAGE(img), &cur, NULL);
    if (cur && !strcmp(cur, name)) return;
    gtk_image_set_from_icon_name(GTK_IMAGE(img), name, GTK_ICON_SIZE_MENU);
    gtk_image_set_pixel_size(GTK_IMAGE(img), px);
}

static void set_icon(GtkWidget *img, const char *name) {
    set_icon_px(img, name, 16);
}

static gboolean bat_low(const StatusInfo *s) {
    return s->bat && !s->bat_charging && !s->bat_full && s->bat_pct <= 15;
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

/* Horizontal battery drawn in the text color: no icon theme has one.
 * Fill at the exact percent, accent color + bolt when charging, red when
 * low. Used in the panel and in the tooltip. */
static gboolean on_bat_draw(GtkWidget *w, cairo_t *cr, gpointer u) {
    (void)u;
    const StatusInfo *s = &g_st;
    int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    GdkRGBA fg, red = { 0.878, 0.106, 0.141, 1.0 };
    gtk_style_context_get_color(gtk_widget_get_style_context(w),
                                gtk_widget_get_state_flags(w), &fg);
    const GdkRGBA *ink = bat_low(s) ? &red : &fg;
    double bw = 20, bh = 11;
    double x = floor((W - bw - 2) / 2) + 0.5, y = floor((H - bh) / 2) + 0.5;

    gdk_cairo_set_source_rgba(cr, ink);
    cairo_set_line_width(cr, 1.2);
    round_rect(cr, x, y, bw, bh, 2.5);
    cairo_stroke(cr);
    round_rect(cr, x + bw + 0.6, y + bh / 2 - 2.5, 2, 5, 0.8);
    cairo_fill(cr);

    double fw = (bw - 4) * s->bat_pct / 100.0;
    if (s->bat_pct > 0 && fw < 1.5) fw = 1.5;
    if (fw > 0) {
        gdk_cairo_set_source_rgba(cr, s->bat_charging || s->bat_full ? &g_accent : ink);
        round_rect(cr, x + 2, y + 2, fw, bh - 4, 1);
        cairo_fill(cr);
    }
    if (s->bat_charging) {
        double cx = x + bw / 2, cy = y + bh / 2;
        cairo_move_to(cr, cx + 1.2, cy - 5.5);
        cairo_line_to(cr, cx - 3.2, cy + 0.9);
        cairo_line_to(cr, cx - 0.3, cy + 0.9);
        cairo_line_to(cr, cx - 1.2, cy + 5.5);
        cairo_line_to(cr, cx + 3.2, cy - 0.9);
        cairo_line_to(cr, cx + 0.3, cy - 0.9);
        cairo_close_path(cr);
        gdk_cairo_set_source_rgba(cr, &g_bgc);
        cairo_set_line_width(cr, 1.6);
        cairo_stroke_preserve(cr);
        gdk_cairo_set_source_rgba(cr, &fg);
        cairo_fill(cr);
    }
    return TRUE;
}

static GtkWidget *bat_area(void) {
    GtkWidget *da = gtk_drawing_area_new();
    gtk_widget_set_has_window(da, FALSE);   /* clicks go to the button */
    gtk_widget_set_size_request(da, 26, 16);
    gtk_widget_set_valign(da, GTK_ALIGN_CENTER);
    g_signal_connect(da, "draw", G_CALLBACK(on_bat_draw), NULL);
    return da;
}

static void status_apply(void) {
    StatusInfo *s = &g_st;
    snd_read(s);
    char pct[16];
    /* TRANSLATORS: battery percent in the panel, e.g. "82%" (fr: "82 %") */
    g_snprintf(pct, sizeof pct, _("%d%%"), s->bat_pct);
    gboolean low = bat_low(s);
    for (int p = 0; p < g_npanels; p++) {
        Panel *pp = &g_panels[p];
        if (!pp->st_btn) continue;
        set_icon(pp->net_img, net_icon(s));
        gtk_widget_set_visible(pp->bt_img, s->bt);
        gtk_widget_set_visible(pp->vol_img, s->snd);
        if (s->snd) set_icon(pp->vol_img, vol_icon(s));
        gtk_widget_set_visible(pp->bat_img, s->bat);
        gtk_widget_set_visible(pp->bat_lbl, s->bat);
        if (s->bat) {
            gtk_widget_queue_draw(pp->bat_img);
            gtk_label_set_text(GTK_LABEL(pp->bat_lbl), pct);
        }
        GtkStyleContext *c = gtk_widget_get_style_context(pp->bat_lbl);
        if (low) gtk_style_context_add_class(c, "low");
        else gtk_style_context_remove_class(c, "low");
    }
}

static gboolean status_poll(gpointer u) {
    (void)u;
    static int n;
    /* PulseAudio started after the panel (autostart order) */
    if (!g_pa_pid && ++n % 5 == 0 && proc_running("pulseaudio")) pa_start();
    net_read(&g_st);
    bat_read(&g_st);
    bt_read(&g_st);
    status_apply();
    return G_SOURCE_CONTINUE;
}

static char *ipv4_of(const char *iface) {
    struct ifaddrs *ifa = NULL;
    char *ip = NULL;
    if (getifaddrs(&ifa) < 0) return NULL;
    for (struct ifaddrs *i = ifa; i && !ip; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || strcmp(i->ifa_name, iface))
            continue;
        char buf[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, buf, sizeof buf))
            ip = g_strdup(buf);
    }
    freeifaddrs(ifa);
    return ip;
}

/* ESSID only on hover, one short fork cached 10 s: query-tooltip fires on
 * every pointer motion */
static const char *essid_of(const char *iface) {
    static char *essid, *for_if;
    static gint64 at;
    gint64 now = g_get_monotonic_time();
    if (for_if && !strcmp(for_if, iface) && now - at < 10 * G_USEC_PER_SEC)
        return essid;
    g_free(essid);
    g_free(for_if);
    essid = NULL;
    for_if = g_strdup(iface);
    at = now;
    const char *bins[] = { "/usr/sbin/iwgetid", "/sbin/iwgetid" };
    for (int i = 0; i < 2 && !essid; i++) {
        if (!g_file_test(bins[i], G_FILE_TEST_IS_EXECUTABLE)) continue;
        char *argv[] = { (char *)bins[i], (char *)iface, "-r", NULL }, *out = NULL;
        if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                         &out, NULL, NULL, NULL) && out && *g_strstrip(out))
            essid = out;
        else
            g_free(out);
    }
    return essid;
}

/* --- tooltip: one row per device, icon + title + detail, reused --- */

typedef struct {
    GtkWidget *row, *icon, *title, *sub;
} TipRow;

static GtkWidget *g_tip;
static TipRow g_tip_net, g_tip_bt, g_tip_vol, g_tip_bat;

static void tip_row(TipRow *r, GtkWidget *icon) {
    r->row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    r->icon = icon;
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    if (GTK_IS_IMAGE(icon))             /* the battery area has its own size */
        gtk_widget_set_size_request(icon, 26, -1);
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
    r->title = gtk_label_new("");
    r->sub = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(r->title), 0.0);
    gtk_label_set_xalign(GTK_LABEL(r->sub), 0.0);
    gtk_style_context_add_class(gtk_widget_get_style_context(r->title), "tip-title");
    gtk_style_context_add_class(gtk_widget_get_style_context(r->sub), "tip-sub");
    gtk_box_pack_start(GTK_BOX(v), r->title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), r->sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(r->row), icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(r->row), v, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(g_tip), r->row, FALSE, FALSE, 0);
}

static void tip_set(TipRow *r, gboolean show, const char *title, const char *sub) {
    gtk_widget_set_visible(r->row, show);
    if (!show) return;
    gtk_label_set_text(GTK_LABEL(r->title), title);
    gtk_label_set_text(GTK_LABEL(r->sub), sub ? sub : "");
    gtk_widget_set_visible(r->sub, sub && *sub);
}

static void tip_build(void) {
    g_tip = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    g_object_ref_sink(g_tip);
    gtk_container_set_border_width(GTK_CONTAINER(g_tip), 8);
    tip_row(&g_tip_net, gtk_image_new());
    GtkWidget *bt = gtk_image_new();
    set_icon_px(bt, "bluetooth-active-symbolic", 20);
    tip_row(&g_tip_bt, bt);
    tip_row(&g_tip_vol, gtk_image_new());
    tip_row(&g_tip_bat, bat_area());
    GtkWidget *hint = gtk_label_new(_("Click: quick settings\nScroll: volume   Middle click: mute"));
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0);
    gtk_style_context_add_class(gtk_widget_get_style_context(hint), "tip-hint");
    gtk_box_pack_start(GTK_BOX(g_tip), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(g_tip), hint, FALSE, FALSE, 0);
    gtk_widget_show_all(g_tip);
}

/* Quick settings (cocon-ctrl) is open: its window is mapped, so it is
 * in _NET_CLIENT_LIST (hidden, it is unmapped and leaves the list). */
static gboolean ctrl_open(void) {
    unsigned long n = 0;
    Window *list = (Window *)xprop(g_root, A_CLIENT_LIST, XA_WINDOW, &n);
    if (!list) return FALSE;
    gboolean open = FALSE;
    GdkDisplay *gd = gdk_display_get_default();
    for (unsigned long i = 0; i < n && !open; i++) {
        XClassHint ch = { NULL, NULL };
        gdk_x11_display_error_trap_push(gd);
        Status ok = XGetClassHint(g_xdpy, list[i], &ch);
        gdk_x11_display_error_trap_pop_ignored(gd);
        if (!ok) continue;
        open = ch.res_name && strcmp(ch.res_name, "cocon-ctrl") == 0;
        if (ch.res_class) XFree(ch.res_class);
        if (ch.res_name) XFree(ch.res_name);
    }
    XFree(list);
    return open;
}

static gboolean on_status_tooltip(GtkWidget *w, gint x, gint y, gboolean kbd,
                                  GtkTooltip *tip, gpointer u) {
    (void)w; (void)x; (void)y; (void)kbd; (void)u;
    /* No tooltip over quick settings: it shows the same, larger */
    if (ctrl_open()) return FALSE;
    StatusInfo *s = &g_st;
    if (!g_tip) tip_build();

    set_icon_px(g_tip_net.icon, net_icon(s), 20);
    if (!s->iface[0])
        tip_set(&g_tip_net, TRUE, _("Offline"), _("No network connection"));
    else {
        char *ip = ipv4_of(s->iface), *sub;
        if (s->wireless) {
            const char *essid = essid_of(s->iface);
            char *sig = g_strdup_printf(_("Signal %d%%"), s->quality);
            sub = ip ? g_strdup_printf("%s  ·  %s", sig, ip) : g_strdup(sig);
            tip_set(&g_tip_net, TRUE, essid ? essid : _("Wi-Fi"), sub);
            g_free(sig);
        } else {
            sub = ip ? g_strdup_printf("%s  ·  %s", s->iface, ip) : g_strdup(s->iface);
            tip_set(&g_tip_net, TRUE, _("Wired"), sub);
        }
        g_free(sub);
        g_free(ip);
    }
    tip_set(&g_tip_bt, s->bt, _("Bluetooth"), _("On"));
    if (s->snd) {
        set_icon_px(g_tip_vol.icon, vol_icon(s), 20);
        char *t = g_strdup_printf(_("Volume %d%%"), s->vol);
        tip_set(&g_tip_vol, TRUE, s->muted ? _("Sound muted") : t, NULL);
        g_free(t);
    } else
        tip_set(&g_tip_vol, FALSE, NULL, NULL);
    if (s->bat) {
        char *t = g_strdup_printf(_("Battery %d%%"), s->bat_pct);
        tip_set(&g_tip_bat, TRUE, t, s->bat_charging ? _("Charging")
                : s->bat_full ? _("Full") : _("On battery"));
        gtk_widget_queue_draw(g_tip_bat.icon);
        g_free(t);
    } else
        tip_set(&g_tip_bat, FALSE, NULL, NULL);
    gtk_tooltip_set_custom(tip, g_tip);
    return TRUE;
}

static void on_status_clicked(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    spawn("cocon-ctrl --toggle");
}

static gboolean on_status_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w; (void)u;
    if (e->type == GDK_BUTTON_PRESS && e->button == 2 && snd_ok()) {
        snd_read(&g_st);
        snd_set(g_st.vol, g_st.muted ? 1 : 0);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_status_scroll(GtkWidget *w, GdkEventScroll *e, gpointer u) {
    (void)w; (void)u;
    static double acc;
    int step = 0;
    if (e->direction == GDK_SCROLL_UP) step = 1;
    else if (e->direction == GDK_SCROLL_DOWN) step = -1;
    else if (e->direction == GDK_SCROLL_SMOOTH) {
        acc -= e->delta_y;
        if (acc >= 1.0) { step = 1; acc = 0; }
        else if (acc <= -1.0) { step = -1; acc = 0; }
    }
    if (step && snd_ok()) {
        snd_read(&g_st);
        snd_set(g_st.vol + step * VOL_STEP, 1);
    }
    return TRUE;
}

static GtkWidget *flat_image(const char *name);

static GtkWidget *status_build(Panel *p) {
    GtkWidget *b = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(b, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "status");
    gtk_widget_add_events(b, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    p->net_img = gtk_image_new();
    p->bt_img = gtk_image_new();
    set_icon(p->bt_img, "bluetooth-active-symbolic");
    p->vol_img = gtk_image_new();
    p->bat_img = bat_area();
    p->bat_lbl = gtk_label_new("");
    GtkWidget *bat = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_box_pack_start(GTK_BOX(bat), p->bat_img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bat), p->bat_lbl, FALSE, FALSE, 0);
    /* the cocon-ctrl icon closes the block: color on the right too, and
     * says where the click goes */
    GtkWidget *ctrl = flat_image("cocon-ctrl");
    gtk_widget_set_margin_start(ctrl, 2);
    gtk_box_pack_start(GTK_BOX(box), p->net_img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), p->bt_img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), p->vol_img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), bat, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), ctrl, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), box);
    gtk_widget_set_has_tooltip(b, TRUE);
    g_signal_connect(b, "query-tooltip", G_CALLBACK(on_status_tooltip), NULL);
    g_signal_connect(b, "clicked", G_CALLBACK(on_status_clicked), NULL);
    g_signal_connect(b, "button-press-event", G_CALLBACK(on_status_press), NULL);
    g_signal_connect(b, "scroll-event", G_CALLBACK(on_status_scroll), NULL);
    p->st_btn = b;
    return b;
}

static void status_start(void) {
    snd_open(NULL);
    if (proc_running("pulseaudio")) pa_start();
    status_poll(NULL);
    if (!g_status_id)
        g_status_id = g_timeout_add_seconds(POLL_S, status_poll, NULL);
}

/* Flat panel icons: <name>-symbolic, no tile, so the glyph gets the
 * whole size. Drawn in the panel text color, its class="warning" parts
 * in the theme accent (light and dark panels alike); reloaded when the
 * theme changes. The tiled <name> when there is no symbolic one. */
static GSList *g_flat;

static void flat_load(GtkWidget *img) {
    const char *name = g_object_get_data(G_OBJECT(img), "flat-icon");
    char *sym = g_strconcat(name, "-symbolic", NULL);
    int px = ICON_PX + 2, sc = gtk_widget_get_scale_factor(img);
    GtkIconInfo *ii = gtk_icon_theme_lookup_icon_for_scale(gtk_icon_theme_get_default(),
        sym, px, sc, GTK_ICON_LOOKUP_FORCE_SIZE);
    GdkPixbuf *pb = ii ? gtk_icon_info_load_symbolic(ii, &g_fgc, NULL, &g_accent,
                                                     NULL, NULL, NULL) : NULL;
    if (pb) {
        cairo_surface_t *s = gdk_cairo_surface_create_from_pixbuf(pb, sc, NULL);
        gtk_image_set_from_surface(GTK_IMAGE(img), s);
        cairo_surface_destroy(s);
        g_object_unref(pb);
    } else {
        gtk_image_set_from_icon_name(GTK_IMAGE(img), name, GTK_ICON_SIZE_MENU);
        gtk_image_set_pixel_size(GTK_IMAGE(img), px);
    }
    if (ii) g_object_unref(ii);
    g_free(sym);
}

static void flat_reload(void) {
    for (GSList *l = g_flat; l; l = l->next) flat_load(l->data);
}

/* the panel is rebuilt on every panel.conf change: drop dead images */
static void flat_gone(GtkWidget *img, gpointer u) {
    (void)u;
    g_flat = g_slist_remove(g_flat, img);
}

static GtkWidget *flat_image(const char *name) {
    GtkWidget *img = gtk_image_new();
    g_object_set_data_full(G_OBJECT(img), "flat-icon", g_strdup(name), g_free);
    g_flat = g_slist_prepend(g_flat, img);
    g_signal_connect(img, "destroy", G_CALLBACK(flat_gone), NULL);
    flat_load(img);
    return img;
}

static GtkWidget *icon_button(const char *icon, const char *tip, GCallback cb) {
    GtkWidget *b = gtk_button_new();
    GtkWidget *img = flat_image(icon);
    gtk_container_add(GTK_CONTAINER(b), img);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, NULL);
    return b;
}

/* ---------- system tray (XEmbed) ---------- */

/* freedesktop System Tray 0.3: own _NET_SYSTEM_TRAY_S<n>, embed the icons
 * in GtkSockets on the primary monitor's panel (a window embeds once).
 * Not taken when another tray already owns the selection. A rebuild
 * (monitors, config) drops the selection and takes it again: the clients
 * see a new manager and dock again. */

#define TRAY_PX (ICON_PX + 2)

static Window     g_tray_owner;
static Window     g_tray_other;                  /* another tray's manager */
static Atom       A_TRAY_SEL, A_TRAY_OPCODE;
static GtkWidget *g_tray_box;

static void on_socket_realize(GtkWidget *s, gpointer u) {
    (void)u;
    /* ParentRelative: the icon shows the panel background through it */
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS     /* no other way to get ParentRelative */
    gdk_window_set_background_pattern(gtk_widget_get_window(s), NULL);
    G_GNUC_END_IGNORE_DEPRECATIONS
}

static void tray_visible(void) {
    if (!g_tray_box) return;
    /* XEmbed sockets and visible SNI buttons (Passive items are hidden) */
    GList *kids = gtk_container_get_children(GTK_CONTAINER(g_tray_box));
    gboolean any = FALSE;
    for (GList *l = kids; l && !any; l = l->next)
        any = gtk_widget_get_visible(l->data);
    gtk_widget_set_visible(g_tray_box, any);
    g_list_free(kids);
}

static gboolean tray_visible_idle(gpointer u) {
    (void)u;
    tray_visible();
    return G_SOURCE_REMOVE;
}

static void on_socket_destroy(GtkWidget *s, gpointer u) {
    (void)s; (void)u;
    g_idle_add(tray_visible_idle, NULL);
}

static void tray_dock(Window w) {
    if (!g_tray_box) return;
    GtkWidget *s = gtk_socket_new();
    gtk_widget_set_size_request(s, TRAY_PX, TRAY_PX);
    gtk_widget_set_valign(s, GTK_ALIGN_CENTER);
    gtk_widget_set_app_paintable(s, TRUE);
    g_signal_connect(s, "realize", G_CALLBACK(on_socket_realize), NULL);
    g_signal_connect(s, "destroy", G_CALLBACK(on_socket_destroy), NULL);
    /* plug-removed: the default handler destroys the socket */
    gtk_box_pack_start(GTK_BOX(g_tray_box), s, FALSE, FALSE, 0);
    gtk_widget_show(s);
    gtk_widget_show(g_tray_box);
    gtk_socket_add_id(GTK_SOCKET(s), w);
    if (!gtk_socket_get_plug_window(GTK_SOCKET(s)))
        gtk_widget_destroy(s);                   /* client gone already */
    DBG("tray: dock 0x%lx\n", w);
}

static void tray_stop(void) {
    if (!g_tray_owner) return;
    XDestroyWindow(g_xdpy, g_tray_owner);
    XFlush(g_xdpy);
    g_tray_owner = None;
}

static void tray_start(void) {
    if (g_tray_owner || !g_npanels) return;
    char name[32];
    g_snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(g_xdpy));
    A_TRAY_SEL = xa(name);
    A_TRAY_OPCODE = xa("_NET_SYSTEM_TRAY_OPCODE");
    Window other = XGetSelectionOwner(g_xdpy, A_TRAY_SEL);
    if (other != None) {
        /* lxpanel while it quits, or a tray of the user's choice: watch
         * its manager window and take the selection when it goes away */
        GdkDisplay *gd = gdk_display_get_default();
        gdk_x11_display_error_trap_push(gd);
        XSelectInput(g_xdpy, other, StructureNotifyMask);
        XSync(g_xdpy, False);
        if (gdk_x11_display_error_trap_pop(gd) == 0)
            g_tray_other = other;
        DBG("tray: %s owned by another tray\n", name);
        return;
    }
    Window o = XCreateSimpleWindow(g_xdpy, g_root, -1, -1, 1, 1, 0, 0, 0);
    long orient = 0;                              /* horizontal */
    XChangeProperty(g_xdpy, o, xa("_NET_SYSTEM_TRAY_ORIENTATION"), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)&orient, 1);
    /* Advertise the panel's visual: an RGBA panel with 32-bit ARGB lets a
     * legacy XEmbed icon match the tray window instead of retrying forever. */
    Visual *xvis = NULL;
    if (panel_uses_alpha()) {
        GdkScreen *scr = gdk_screen_get_default();
        GdkVisual *gvis = scr ? gdk_screen_get_rgba_visual(scr) : NULL;
        xvis = gvis ? gdk_x11_visual_get_xvisual(gvis) : NULL;
    }
    long vid = XVisualIDFromVisual(xvis ? xvis
            : DefaultVisual(g_xdpy, DefaultScreen(g_xdpy)));
    XChangeProperty(g_xdpy, o, xa("_NET_SYSTEM_TRAY_VISUAL"), XA_VISUALID, 32,
                    PropModeReplace, (unsigned char *)&vid, 1);
    /* symbolic tray icons follow the panel text color */
    GdkRGBA fg;
    gtk_style_context_get_color(gtk_widget_get_style_context(g_panels[0].clock_lbl),
                                GTK_STATE_FLAG_NORMAL, &fg);
    long col[12] = { fg.red * 65535, fg.green * 65535, fg.blue * 65535,
                     0xe0e0, 0x1b1b, 0x2424,      /* error */
                     0xf5f5, 0xc2c2, 0x1111,      /* warning */
                     0x3333, 0xd1d1, 0x7a7a };    /* success */
    XChangeProperty(g_xdpy, o, xa("_NET_SYSTEM_TRAY_COLORS"), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)col, 12);
    Time t = gdk_x11_get_server_time(gtk_widget_get_window(g_panels[0].win));
    XSetSelectionOwner(g_xdpy, A_TRAY_SEL, o, t);
    if (XGetSelectionOwner(g_xdpy, A_TRAY_SEL) != o) {
        XDestroyWindow(g_xdpy, o);
        return;
    }
    g_tray_owner = o;
    XEvent e;
    memset(&e, 0, sizeof e);
    e.xclient.type = ClientMessage;
    e.xclient.window = g_root;
    e.xclient.message_type = xa("MANAGER");
    e.xclient.format = 32;
    e.xclient.data.l[0] = t;
    e.xclient.data.l[1] = A_TRAY_SEL;
    e.xclient.data.l[2] = o;
    XSendEvent(g_xdpy, g_root, False, StructureNotifyMask, &e);
    XFlush(g_xdpy);
    DBG("tray: %s owned\n", name);
}

/* from xfilter: dock requests and losing the selection */
static gboolean tray_event(XEvent *e) {
    if (g_tray_other && e->type == DestroyNotify
        && e->xdestroywindow.window == g_tray_other) {
        DBG("tray: the other tray left\n");
        g_tray_other = None;
        tray_start();
        return TRUE;
    }
    if (!g_tray_owner) return FALSE;
    if (e->type == ClientMessage && e->xclient.window == g_tray_owner
        && e->xclient.message_type == A_TRAY_OPCODE) {
        if (e->xclient.data.l[1] == 0)            /* SYSTEM_TRAY_REQUEST_DOCK */
            tray_dock((Window)e->xclient.data.l[2]);
        return TRUE;                              /* balloon messages: ignored */
    }
    if (e->type == SelectionClear && e->xselectionclear.window == g_tray_owner
        && e->xselectionclear.selection == A_TRAY_SEL) {
        DBG("tray: selection taken by another tray\n");
        XDestroyWindow(g_xdpy, g_tray_owner);
        g_tray_owner = None;
        return TRUE;
    }
    return FALSE;
}

/* ---------- StatusNotifierItem (D-Bus tray) ---------- */

/* The panel is both the StatusNotifierWatcher (apps register there) and
 * the host (it shows the items), in the tray box next to the XEmbed
 * sockets. Qt, Electron and libayatana-appindicator apps switch from
 * XEmbed to SNI as soon as a watcher is on the bus. Menus come through
 * com.canonical.dbusmenu, fetched at each click (always fresh, nothing
 * kept in sync). If another watcher owns the name, the panel waits in the
 * D-Bus queue like for notifications. */

#define SNW_NAME   "org.kde.StatusNotifierWatcher"
#define SNW_PATH   "/StatusNotifierWatcher"
#define SNI_IFACE  "org.kde.StatusNotifierItem"
#define MENU_IFACE "com.canonical.dbusmenu"
#define PROPS_IFACE "org.freedesktop.DBus.Properties"

typedef struct {
    char       *key;            /* "bus/path": what the watcher lists */
    char       *name, *path;    /* bus name as registered, object path */
    char       *owner;          /* unique name once it appeared */
    guint       watch, sig, refresh;
    GtkWidget  *btn, *img;
    char       *status, *icon, *att_icon, *theme_path, *menu, *tip;
    GdkPixbuf  *pix, *att_pix;
    gboolean    item_is_menu;
} Sni;

static GList *g_snis;             /* Sni*, registration order */
static GdkEvent *g_sni_ev;        /* the click that asked for a menu */
static guint  g_snw_reg;

static const char SNW_XML[] =
    "<node><interface name='" SNW_NAME "'>"
    "<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
    "<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
    "<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
    "<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
    "<property name='ProtocolVersion' type='i' access='read'/>"
    "<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierHostRegistered'/>"
    "<signal name='StatusNotifierHostUnregistered'/>"
    "</interface></node>";

static void sni_button(Sni *s);

static void snw_emit(const char *sig, const char *key) {
    if (g_bus)
        g_dbus_connection_emit_signal(g_bus, NULL, SNW_PATH, SNW_NAME, sig,
                                      key ? g_variant_new("(s)", key) : NULL, NULL);
}

static void sni_free(Sni *s) {
    if (s->watch) g_bus_unwatch_name(s->watch);
    if (s->sig) g_dbus_connection_signal_unsubscribe(g_bus, s->sig);
    if (s->refresh) g_source_remove(s->refresh);
    if (s->btn) gtk_widget_destroy(s->btn);
    g_clear_object(&s->pix);
    g_clear_object(&s->att_pix);
    g_free(s->key); g_free(s->name); g_free(s->path); g_free(s->owner);
    g_free(s->status); g_free(s->icon); g_free(s->att_icon);
    g_free(s->theme_path); g_free(s->menu); g_free(s->tip);
    g_free(s);
}

static void sni_remove(Sni *s) {
    DBG("sni: remove %s\n", s->key);
    g_snis = g_list_remove(g_snis, s);
    snw_emit("StatusNotifierItemUnregistered", s->key);
    sni_free(s);
    tray_visible();
}

/* Tray icons follow [tray] icon-size, not the 18px status-icon ICON_PX.
 * The target is in device pixels when GTK reports a HiDPI scale factor. */
static int tray_target_px(GtkWidget *w) {
    int sc = w ? gtk_widget_get_scale_factor(w) : 1;
    if (sc < 1) sc = 1;
    return MAX(1, g_cfg.tray_icon_px * sc);
}

/* IconPixmap: a(iiay), ARGB32 in network byte order; take the smallest
 * source at least the target size, else the largest, then fit in apply. */
static GdkPixbuf *sni_pixmap(GVariant *v, int target) {
    GVariantIter it;
    gint32 w, h;
    GVariant *data, *best = NULL;
    int bw = 0, bh = 0;
    g_variant_iter_init(&it, v);
    while (g_variant_iter_next(&it, "(ii@ay)", &w, &h, &data)) {
        gsize n = g_variant_get_size(data);
        gboolean better = !best || (bw < target ? w > bw : (w >= target && w < bw));
        if (w > 0 && h > 0 && n >= (gsize)w * h * 4 && better) {
            if (best) g_variant_unref(best);
            best = data; bw = w; bh = h;
        } else
            g_variant_unref(data);
    }
    if (!best) return NULL;
    const guchar *src = g_variant_get_data(best);
    guchar *rgba = g_malloc((gsize)bw * bh * 4);
    for (int i = 0; i < bw * bh; i++) {
        rgba[i * 4 + 0] = src[i * 4 + 1];
        rgba[i * 4 + 1] = src[i * 4 + 2];
        rgba[i * 4 + 2] = src[i * 4 + 3];
        rgba[i * 4 + 3] = src[i * 4 + 0];
    }
    g_variant_unref(best);
    GdkPixbuf *pb = gdk_pixbuf_new_from_data(rgba, GDK_COLORSPACE_RGB, TRUE, 8,
                                             bw, bh, bw * 4,
                                             (GdkPixbufDestroyNotify)g_free, NULL);
    return pb;
}

/* icon name (or file path), looked up in IconThemePath first */
static GdkPixbuf *sni_icon_named(Sni *s, const char *name, int target) {
    if (!name || !*name) return NULL;
    if (*name == '/')
        return gdk_pixbuf_new_from_file_at_size(name, target, target, NULL);
    GtkIconTheme *th = gtk_icon_theme_get_default();
    if (s->theme_path && *s->theme_path) {
        gchar **paths; gint n;
        gboolean have = FALSE;
        gtk_icon_theme_get_search_path(th, &paths, &n);
        for (int i = 0; i < n && !have; i++)
            have = !strcmp(paths[i], s->theme_path);
        g_strfreev(paths);
        if (!have) gtk_icon_theme_append_search_path(th, s->theme_path);
    }
    int sc = gtk_widget_get_scale_factor(s->img ? s->img : s->btn);
    return gtk_icon_theme_load_icon_for_scale(th, name, target / (sc > 0 ? sc : 1),
        sc > 0 ? sc : 1, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
}

static GdkPixbuf *sni_fit(GdkPixbuf *pb, int target) {
    if (pb == NULL) return NULL;
    if (gdk_pixbuf_get_width(pb) == target && gdk_pixbuf_get_height(pb) == target)
        return g_object_ref(pb);
    return gdk_pixbuf_scale_simple(pb, target, target, GDK_INTERP_BILINEAR);
}

static void sni_apply(Sni *s) {
    if (!s->btn) return;
    int target = tray_target_px(s->img ? s->img : s->btn);
    gboolean att = s->status && !strcmp(s->status, "NeedsAttention");
    GdkPixbuf *pb = NULL;
    if (att) pb = sni_icon_named(s, s->att_icon, target);
    if (!pb && att && s->att_pix) pb = sni_fit(s->att_pix, target);
    if (!pb) pb = sni_icon_named(s, s->icon, target);
    if (!pb && s->pix) pb = sni_fit(s->pix, target);
    if (pb) {
        gtk_image_set_from_pixbuf(GTK_IMAGE(s->img), pb);
        g_object_unref(pb);
    } else
        gtk_image_set_from_icon_name(GTK_IMAGE(s->img), "application-x-executable",
                                     GTK_ICON_SIZE_MENU);
    gtk_widget_set_tooltip_text(s->btn, s->tip);
    gtk_widget_set_visible(s->btn, !s->status || strcmp(s->status, "Passive"));
    tray_visible();
}

static char *sni_str(GVariant *v) {
    if (g_variant_is_of_type(v, G_VARIANT_TYPE_STRING)
        || g_variant_is_of_type(v, G_VARIANT_TYPE_OBJECT_PATH))
        return g_variant_dup_string(v, NULL);
    return NULL;
}

static void on_sni_props(GObject *o, GAsyncResult *r, gpointer u) {
    char *key = u;
    GVariant *ret = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, NULL);
    Sni *s = NULL;
    for (GList *l = g_snis; l && !s; l = l->next)
        if (!strcmp(((Sni *)l->data)->key, key)) s = l->data;
    g_free(key);
    if (!ret) return;
    if (!s) { g_variant_unref(ret); return; }
    char *title = NULL;
    GVariantIter *it;
    const char *k;
    GVariant *v;
    g_variant_get(ret, "(a{sv})", &it);
    while (g_variant_iter_loop(it, "{&sv}", &k, &v)) {
        if (!strcmp(k, "Status")) { g_free(s->status); s->status = sni_str(v); }
        else if (!strcmp(k, "IconName")) { g_free(s->icon); s->icon = sni_str(v); }
        else if (!strcmp(k, "AttentionIconName")) { g_free(s->att_icon); s->att_icon = sni_str(v); }
        else if (!strcmp(k, "IconThemePath")) { g_free(s->theme_path); s->theme_path = sni_str(v); }
        else if (!strcmp(k, "Menu")) { g_free(s->menu); s->menu = sni_str(v); }
        else if (!strcmp(k, "Title")) { g_free(title); title = sni_str(v); }
        else if (!strcmp(k, "ItemIsMenu") && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN))
            s->item_is_menu = g_variant_get_boolean(v);
        else if (!strcmp(k, "IconPixmap") && g_variant_is_of_type(v, G_VARIANT_TYPE("a(iiay)"))) {
            g_clear_object(&s->pix); s->pix = sni_pixmap(v, tray_target_px(s->img));
        } else if (!strcmp(k, "AttentionIconPixmap") && g_variant_is_of_type(v, G_VARIANT_TYPE("a(iiay)"))) {
            g_clear_object(&s->att_pix); s->att_pix = sni_pixmap(v, tray_target_px(s->img));
        } else if (!strcmp(k, "ToolTip") && g_variant_is_of_type(v, G_VARIANT_TYPE("(sa(iiay)ss)"))) {
            const char *tt, *td;
            g_variant_get(v, "(&s@a(iiay)&s&s)", NULL, NULL, &tt, &td);
            g_free(s->tip);
            /* the description may carry markup: keep the plain text */
            char *plain = NULL;
            if (*td && !pango_parse_markup(td, -1, 0, NULL, &plain, NULL, NULL))
                plain = g_strdup(td);
            s->tip = *tt && plain && *plain ? g_strdup_printf("%s\n%s", tt, plain)
                   : g_strdup(*tt ? tt : plain);
            g_free(plain);
        }
    }
    g_variant_iter_free(it);
    if ((!s->tip || !*s->tip) && title) { g_free(s->tip); s->tip = title; title = NULL; }
    g_free(title);
    g_variant_unref(ret);
    DBG("sni: %s status=%s icon=%s menu=%s\n", s->key, s->status, s->icon, s->menu);
    sni_apply(s);
}

static void sni_fetch(Sni *s) {
    if (!s->owner) return;
    g_dbus_connection_call(g_bus, s->owner, s->path, PROPS_IFACE, "GetAll",
                           g_variant_new("(s)", SNI_IFACE), G_VARIANT_TYPE("(a{sv})"),
                           G_DBUS_CALL_FLAGS_NONE, 2000, NULL, on_sni_props,
                           g_strdup(s->key));
}

static gboolean sni_refresh(gpointer u) {
    Sni *s = u;
    s->refresh = 0;
    sni_fetch(s);
    return G_SOURCE_REMOVE;
}

/* NewIcon, NewStatus, NewToolTip...: one GetAll for a burst of them */
static void on_sni_signal(GDBusConnection *c, const char *sender, const char *path,
                          const char *iface, const char *sig, GVariant *p, gpointer u) {
    (void)c; (void)sender; (void)path; (void)iface; (void)sig; (void)p;
    Sni *s = u;
    if (!s->refresh) s->refresh = g_timeout_add(100, sni_refresh, s);
}

static void on_sni_appeared(GDBusConnection *c, const char *name, const char *owner,
                            gpointer u) {
    (void)name;
    Sni *s = u;
    if (s->owner && !strcmp(s->owner, owner)) return;
    g_free(s->owner);
    s->owner = g_strdup(owner);
    if (s->sig) g_dbus_connection_signal_unsubscribe(c, s->sig);
    s->sig = g_dbus_connection_signal_subscribe(c, owner, SNI_IFACE, NULL, s->path,
                                                NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                on_sni_signal, s, NULL);
    sni_fetch(s);
}

static gboolean sni_remove_idle(gpointer u) {
    if (g_list_find(g_snis, u)) sni_remove(u);
    return G_SOURCE_REMOVE;
}

static void on_sni_vanished(GDBusConnection *c, const char *name, gpointer u) {
    (void)c; (void)name;
    /* not from inside the watch callback: sni_remove unwatches */
    g_idle_add(sni_remove_idle, u);
}

/* service: a bus name (path /StatusNotifierItem) or an object path on the
 * sender's connection (libappindicator) */
static void sni_register(const char *sender, const char *service) {
    const char *name = *service == '/' ? sender : service;
    const char *path = *service == '/' ? service : "/StatusNotifierItem";
    char *key = g_strconcat(name, path, NULL);
    for (GList *l = g_snis; l; l = l->next)
        if (!strcmp(((Sni *)l->data)->key, key)) { g_free(key); return; }
    Sni *s = g_new0(Sni, 1);
    s->key = key;
    s->name = g_strdup(name);
    s->path = g_strdup(path);
    g_snis = g_list_append(g_snis, s);
    DBG("sni: register %s\n", key);
    sni_button(s);
    s->watch = g_bus_watch_name_on_connection(g_bus, name, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                              on_sni_appeared, on_sni_vanished, s, NULL);
    snw_emit("StatusNotifierItemRegistered", key);
}

static void on_snw_call(GDBusConnection *c, const char *sender, const char *path,
                        const char *iface, const char *method, GVariant *p,
                        GDBusMethodInvocation *inv, gpointer u) {
    (void)c; (void)path; (void)iface; (void)u;
    const char *arg;
    g_variant_get(p, "(&s)", &arg);
    if (!strcmp(method, "RegisterStatusNotifierItem"))
        sni_register(sender, arg);
    /* RegisterStatusNotifierHost: the panel is the only host */
    g_dbus_method_invocation_return_value(inv, NULL);
}

static GVariant *on_snw_prop(GDBusConnection *c, const char *sender, const char *path,
                             const char *iface, const char *prop, GError **err,
                             gpointer u) {
    (void)c; (void)sender; (void)path; (void)iface; (void)err; (void)u;
    if (!strcmp(prop, "IsStatusNotifierHostRegistered"))
        return g_variant_new_boolean(TRUE);
    if (!strcmp(prop, "ProtocolVersion"))
        return g_variant_new_int32(0);
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
    for (GList *l = g_snis; l; l = l->next)
        g_variant_builder_add(&b, "s", ((Sni *)l->data)->key);
    return g_variant_builder_end(&b);
}

static void on_snw_owned(GDBusConnection *c, const char *name, gpointer u) {
    (void)c; (void)u;
    DBG("%s: owned\n", name);
    snw_emit("StatusNotifierHostRegistered", NULL);
}

static void on_snw_lost(GDBusConnection *c, const char *name, gpointer u) {
    (void)c; (void)u;
    DBG("%s: lost or queued (another watcher)\n", name);
}

/* --- dbusmenu: layout (ia{sv}av) turned into a GtkMenu --- */

static void sni_call(Sni *s, const char *method, GVariant *args) {
    if (s->owner)
        g_dbus_connection_call(g_bus, s->owner, s->path, SNI_IFACE, method, args,
                               NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
    else
        g_variant_unref(g_variant_ref_sink(args));
}

static void menu_event(Sni *s, gint32 id, const char *what) {
    if (s->owner && s->menu)
        g_dbus_connection_call(g_bus, s->owner, s->menu, MENU_IFACE, "Event",
                               g_variant_new("(isvu)", id, what, g_variant_new_int32(0),
                                             (guint32)(g_get_real_time() / 1000)),
                               NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
}

static void on_dbm_item(GtkMenuItem *it, gpointer u) {
    Sni *s = u;
    if (!g_list_find(g_snis, s)) return;
    menu_event(s, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(it), "dbm-id")), "clicked");
}

static void dbm_fill(Sni *s, GtkWidget *menu, GVariant *children) {
    GVariantIter it;
    GVariant *child;
    g_variant_iter_init(&it, children);
    while ((child = g_variant_iter_next_value(&it))) {
        GVariant *node = g_variant_get_variant(child);
        gint32 id;
        GVariant *props, *kids;
        g_variant_get(node, "(i@a{sv}@av)", &id, &props, &kids);
        const char *label = "", *type = "", *toggle = "";
        gboolean enabled = TRUE, visible = TRUE;
        gint32 state = 0;
        g_variant_lookup(props, "label", "&s", &label);
        g_variant_lookup(props, "type", "&s", &type);
        g_variant_lookup(props, "toggle-type", "&s", &toggle);
        g_variant_lookup(props, "toggle-state", "i", &state);
        g_variant_lookup(props, "enabled", "b", &enabled);
        g_variant_lookup(props, "visible", "b", &visible);
        GtkWidget *mi;
        if (!strcmp(type, "separator")) {
            mi = gtk_separator_menu_item_new();
        } else {
            if (!strcmp(toggle, "checkmark") || !strcmp(toggle, "radio")) {
                mi = gtk_check_menu_item_new_with_mnemonic(label);
                gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mi), state == 1);
                gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(mi),
                                                      !strcmp(toggle, "radio"));
            } else
                mi = gtk_menu_item_new_with_mnemonic(label);
            g_object_set_data(G_OBJECT(mi), "dbm-id", GINT_TO_POINTER(id));
            if (g_variant_n_children(kids)) {
                GtkWidget *sub = gtk_menu_new();
                dbm_fill(s, sub, kids);
                gtk_menu_item_set_submenu(GTK_MENU_ITEM(mi), sub);
            } else
                /* after set_active: no click sent while building */
                g_signal_connect(mi, "activate", G_CALLBACK(on_dbm_item), s);
            gtk_widget_set_sensitive(mi, enabled);
        }
        gtk_widget_set_visible(mi, visible);
        gtk_widget_set_no_show_all(mi, TRUE);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
        g_variant_unref(props);
        g_variant_unref(kids);
        g_variant_unref(node);
        g_variant_unref(child);
    }
}

static void on_dbm_closed(GtkMenuShell *m, gpointer u) {
    Sni *s = u;
    if (g_list_find(g_snis, s)) menu_event(s, 0, "closed");
    menu_destroy(m, NULL);
}

static void on_dbm_layout(GObject *o, GAsyncResult *r, gpointer u) {
    char *key = u;
    GError *err = NULL;
    GVariant *ret = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, &err);
    Sni *s = NULL;
    for (GList *l = g_snis; l && !s; l = l->next)
        if (!strcmp(((Sni *)l->data)->key, key)) s = l->data;
    g_free(key);
    if (!ret) {
        DBG("sni: GetLayout: %s\n", err->message);
        g_error_free(err);
        return;
    }
    if (s && s->btn) {
        guint rev;
        gint32 id;
        GVariant *props, *kids;
        g_variant_get(ret, "(u(i@a{sv}@av))", &rev, &id, &props, &kids);
        GtkWidget *menu = gtk_menu_new();
        dbm_fill(s, menu, kids);
        g_variant_unref(props);
        g_variant_unref(kids);
        g_signal_connect(menu, "deactivate", G_CALLBACK(on_dbm_closed), s);
        menu_event(s, 0, "opened");
        gtk_menu_attach_to_widget(GTK_MENU(menu), s->btn, NULL);
        /* the click as trigger: pointer grab, no mnemonic underlines */
        GdkGravity anchor = g_cfg.bottom ? GDK_GRAVITY_NORTH_WEST : GDK_GRAVITY_SOUTH_WEST;
        GdkGravity gravity = g_cfg.bottom ? GDK_GRAVITY_SOUTH_WEST : GDK_GRAVITY_NORTH_WEST;
        gtk_menu_popup_at_widget(GTK_MENU(menu), s->btn, anchor, gravity, g_sni_ev);
    }
    g_variant_unref(ret);
}

static void sni_menu(Sni *s) {
    if (!s->owner || !s->menu) return;
    g_dbus_connection_call(g_bus, s->owner, s->menu, MENU_IFACE, "AboutToShow",
                           g_variant_new("(i)", 0), NULL, G_DBUS_CALL_FLAGS_NONE,
                           1000, NULL, NULL, NULL);
    const char *none[] = { NULL };
    g_dbus_connection_call(g_bus, s->owner, s->menu, MENU_IFACE, "GetLayout",
                           g_variant_new("(ii^as)", 0, -1, none),
                           G_VARIANT_TYPE("(u(ia{sv}av))"), G_DBUS_CALL_FLAGS_NONE,
                           2000, NULL, on_dbm_layout, g_strdup(s->key));
}

/* --- the item button --- */

static void on_sni_activated(GObject *o, GAsyncResult *r, gpointer u) {
    char *key = u;
    GError *err = NULL;
    GVariant *ret = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, &err);
    if (ret) g_variant_unref(ret);
    else {
        /* no Activate (most appindicator apps): the menu instead */
        for (GList *l = g_snis; l; l = l->next)
            if (!strcmp(((Sni *)l->data)->key, key)) sni_menu(l->data);
        g_error_free(err);
    }
    g_free(key);
}

static gboolean on_sni_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w;
    Sni *s = u;
    if (e->type != GDK_BUTTON_PRESS || !s->owner) return TRUE;
    int x = e->x_root, y = e->y_root;
    if (g_sni_ev) gdk_event_free(g_sni_ev);
    g_sni_ev = gdk_event_copy((GdkEvent *)e);   /* menus open on the reply */
    if (e->button == 1) {
        if (s->item_is_menu && s->menu)
            sni_menu(s);
        else
            g_dbus_connection_call(g_bus, s->owner, s->path, SNI_IFACE, "Activate",
                                   g_variant_new("(ii)", x, y), NULL,
                                   G_DBUS_CALL_FLAGS_NONE, 2000, NULL,
                                   on_sni_activated, g_strdup(s->key));
    } else if (e->button == 2)
        sni_call(s, "SecondaryActivate", g_variant_new("(ii)", x, y));
    else if (e->button == 3) {
        if (s->menu) sni_menu(s);
        else sni_call(s, "ContextMenu", g_variant_new("(ii)", x, y));
    }
    return TRUE;
}

static gboolean on_sni_scroll(GtkWidget *w, GdkEventScroll *e, gpointer u) {
    (void)w;
    int d = 0;
    const char *o = "vertical";
    switch (e->direction) {
    case GDK_SCROLL_UP:    d = 1; break;
    case GDK_SCROLL_DOWN:  d = -1; break;
    case GDK_SCROLL_LEFT:  d = -1; o = "horizontal"; break;
    case GDK_SCROLL_RIGHT: d = 1; o = "horizontal"; break;
    default: return FALSE;          /* smooth: the discrete event follows */
    }
    sni_call(u, "Scroll", g_variant_new("(is)", d, o));
    return TRUE;
}

static void on_sni_btn_destroy(GtkWidget *b, gpointer u) {
    Sni *s = u;
    if (s->btn == b) s->btn = s->img = NULL;
}

static void sni_button(Sni *s) {
    if (!g_tray_box || s->btn) return;
    s->btn = gtk_button_new();
    s->img = gtk_image_new();
    gtk_container_add(GTK_CONTAINER(s->btn), s->img);
    gtk_button_set_relief(GTK_BUTTON(s->btn), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(s->btn, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(s->btn), "sni");
    gtk_widget_add_events(s->btn, GDK_SCROLL_MASK);
    g_signal_connect(s->btn, "button-press-event", G_CALLBACK(on_sni_press), s);
    g_signal_connect(s->btn, "scroll-event", G_CALLBACK(on_sni_scroll), s);
    g_signal_connect(s->btn, "destroy", G_CALLBACK(on_sni_btn_destroy), s);
    gtk_widget_show(s->img);
    gtk_widget_set_no_show_all(s->btn, TRUE);
    gtk_box_pack_start(GTK_BOX(g_tray_box), s->btn, FALSE, FALSE, 0);
    sni_apply(s);
}

/* after a panel rebuild: the buttons died with the old tray box */
static void sni_rebuild(void) {
    for (GList *l = g_snis; l; l = l->next)
        sni_button(l->data);
}

static void sni_start(GApplication *app) {
    if (!g_bus) g_bus = g_application_get_dbus_connection(app);
    if (!g_bus || g_snw_reg) return;
    static const GDBusInterfaceVTable vt = { on_snw_call, on_snw_prop, NULL, { 0 } };
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(SNW_XML, NULL);
    if (!info) return;
    g_snw_reg = g_dbus_connection_register_object(g_bus, SNW_PATH, info->interfaces[0],
                                                  &vt, NULL, NULL, NULL);
    g_dbus_node_info_unref(info);
    g_bus_own_name_on_connection(g_bus, SNW_NAME, G_BUS_NAME_OWNER_FLAGS_NONE,
                                 on_snw_owned, on_snw_lost, NULL, NULL);
}

/* Right-click on the panel (window buttons keep their own menu):
 * the panel settings live in cocon-prefs. */
static void on_prefs_item(GtkMenuItem *it, gpointer u) {
    (void)it; (void)u;
    spawn("cocon-prefs panel");
}

static gboolean on_panel_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w; (void)u;
    if (e->type != GDK_BUTTON_PRESS || e->button != 3) return FALSE;
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *it = gtk_menu_item_new_with_label(_("Panel Preferences"));
    g_signal_connect(it, "activate", G_CALLBACK(on_prefs_item), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    g_signal_connect(menu, "deactivate", G_CALLBACK(menu_destroy), NULL);
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)e);
    return TRUE;
}

/* reserve the top or bottom of the monitor: maximized windows stop at the panel */
static void on_panel_realize(GtkWidget *w, gpointer u) {
    Panel *p = u;
    Window xid = gdk_x11_window_get_xid(gtk_widget_get_window(w));
    long s[12];
    panel_strut_fill(s, &p->geo, g_cfg.height, g_cfg.bottom,
                     DisplayHeight(g_xdpy, DefaultScreen(g_xdpy)));
    XChangeProperty(g_xdpy, xid, xa("_NET_WM_STRUT_PARTIAL"), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)s, 12);
    /* a real background: the tray sockets are ParentRelative */
    panel_set_bg(p);
    XChangeProperty(g_xdpy, xid, xa("_NET_WM_STRUT"), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)s, 4);
}

static void panel_build(int i, GdkMonitor *mon) {
    Panel *p = &g_panels[i];
    memset(p, 0, sizeof *p);
    gdk_monitor_get_geometry(mon, &p->geo);

    p->win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    if (panel_uses_alpha()) {
        GdkScreen *scr = gtk_widget_get_screen(p->win);
        GdkVisual *vis = scr ? gdk_screen_get_rgba_visual(scr) : NULL;
        if (vis) gtk_widget_set_visual(p->win, vis);
    }
    gtk_widget_set_name(p->win, "cocon-panel");
    gtk_window_set_title(GTK_WINDOW(p->win), "Cocon Panel");
    gtk_window_set_decorated(GTK_WINDOW(p->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(p->win), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(p->win), GDK_WINDOW_TYPE_HINT_DOCK);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(p->win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(p->win), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(p->win), FALSE);
    gtk_window_stick(GTK_WINDOW(p->win));
    gtk_widget_set_size_request(p->win, p->geo.width, g_cfg.height);
    gtk_window_move(GTK_WINDOW(p->win), p->geo.x,
                    panel_y(&p->geo, g_cfg.height, g_cfg.bottom));
    g_signal_connect(p->win, "realize", G_CALLBACK(on_panel_realize), p);
    gtk_widget_add_events(p->win, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(p->win, "button-press-event", G_CALLBACK(on_panel_press), NULL);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

    /* start: dash, desktops, windows; scroll switches desktop */
    GtkWidget *sev = gtk_event_box_new();
    gtk_widget_add_events(sev, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(sev, "scroll-event", G_CALLBACK(on_start_scroll), NULL);
    GtkWidget *start = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(start, EDGE_PX);   /* off the screen edge */
    gtk_container_add(GTK_CONTAINER(sev), start);
    gtk_box_pack_start(GTK_BOX(start),
        icon_button("cocon-dash", _("Applications"), G_CALLBACK(on_dash)), FALSE, FALSE, 0);
    p->desks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(p->desks), "desks");
    gtk_box_pack_start(GTK_BOX(start), p->desks, FALSE, FALSE, 0);
    p->tasks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    /* every window button the width of the widest (TITLE_CHARS at most),
     * equal shares when short of room. Not width_chars on the label: it
     * is also its minimum, the buttons would no longer shrink. */
    gtk_box_set_homogeneous(GTK_BOX(p->tasks), TRUE);
    gtk_box_pack_start(GTK_BOX(start), p->tasks, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), sev, FALSE, FALSE, 0);

    /* clock: at the exact middle, or at the right end after the status */
    p->clock = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(p->clock), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(p->clock, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(p->clock), "clock");
    if (g_cfg.clock_right)
        gtk_style_context_add_class(gtk_widget_get_style_context(p->clock), "right");
    p->clock_lbl = gtk_label_new("");
    GtkWidget *cbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    p->dnd_img = gtk_image_new_from_icon_name("notifications-disabled-symbolic",
                                              GTK_ICON_SIZE_MENU);
    gtk_image_set_pixel_size(GTK_IMAGE(p->dnd_img), 14);
    p->dot = gtk_drawing_area_new();
    gtk_widget_set_has_window(p->dot, FALSE);   /* clicks go to the clock */
    gtk_widget_set_size_request(p->dot, 14, 14);
    gtk_widget_set_valign(p->dot, GTK_ALIGN_CENTER);
    g_signal_connect(p->dot, "draw", G_CALLBACK(on_dot_draw), NULL);
    gtk_box_pack_start(GTK_BOX(cbox), p->dnd_img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cbox), p->clock_lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cbox), p->dot, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(p->clock), cbox);
    g_signal_connect(p->clock, "clicked", G_CALLBACK(on_clock_clicked), p);
    if (!g_cfg.clock_right)
        gtk_box_set_center_widget(GTK_BOX(bar), p->clock);

    /* end: status block (opens cocon-ctrl) */
    GtkWidget *end = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_margin_end(end, EDGE_PX);
    p->tray = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_end(p->tray, 6);
    gtk_widget_set_no_show_all(p->tray, TRUE);
    gtk_box_pack_start(GTK_BOX(end), p->tray, FALSE, FALSE, 0);
    p->upd_btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(p->upd_btn), GTK_RELIEF_NONE);
    gtk_widget_set_can_focus(p->upd_btn, FALSE);
    gtk_widget_set_valign(p->upd_btn, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(p->upd_btn), "update");
    GtkWidget *upd_dot = gtk_drawing_area_new();
    gtk_widget_set_has_window(upd_dot, FALSE);
    gtk_widget_set_size_request(upd_dot, 14, 14);
    gtk_widget_set_valign(upd_dot, GTK_ALIGN_CENTER);
    g_signal_connect(upd_dot, "draw", G_CALLBACK(on_dot_draw), NULL);
    gtk_container_add(GTK_CONTAINER(p->upd_btn), upd_dot);
    g_signal_connect(p->upd_btn, "clicked", G_CALLBACK(on_updates_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(end), p->upd_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(end),
        status_build(p), FALSE, FALSE, 0);
    if (g_cfg.clock_right)
        gtk_box_pack_start(GTK_BOX(end), p->clock, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar), end, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(p->win), bar);
    gtk_widget_show_all(p->win);
    panel_updates_apply(p);
}

static void panels_destroy(void) {
    tray_stop();
    g_tray_box = NULL;
    for (GList *l = g_tasks; l; l = l->next)
        task_unbutton(l->data);
    for (int i = 0; i < g_npanels; i++) {
        gtk_widget_destroy(g_panels[i].win);
        if (g_panels[i].bg_pat) cairo_pattern_destroy(g_panels[i].bg_pat);
        if (g_panels[i].bg_surf) cairo_surface_destroy(g_panels[i].bg_surf);
    }
    g_npanels = 0;
}

static gboolean panels_rebuild(gpointer u) {
    (void)u;
    g_rebuild_id = 0;
    g_upd_count = updates_count(PKGS_UP);
    panels_destroy();
    if (g_cal) cal_hide();
    GdkDisplay *d = gdk_display_get_default();
    int sw = DisplayWidth(g_xdpy, DefaultScreen(g_xdpy));
    int sh = DisplayHeight(g_xdpy, DefaultScreen(g_xdpy));
    int n = MIN(gdk_display_get_n_monitors(d), MAX_PANELS);
    gboolean rehome = g_last_screen_w >= 0 &&
        (sw != g_last_screen_w || sh != g_last_screen_h ||
         n != g_last_monitors);
    g_last_screen_w = sw;
    g_last_screen_h = sh;
    g_last_monitors = n;
    for (int i = 0; i < n; i++)
        panel_build(i, gdk_display_get_monitor(d, i));
    g_npanels = n;
    GdkMonitor *prim = gdk_display_get_primary_monitor(d);
    for (int i = 0; i < n; i++)
        if (!g_tray_box || gdk_display_get_monitor(d, i) == prim)
            g_tray_box = g_panels[i].tray;
    tray_start();
    sni_rebuild();
    clock_update();
    clock_arm();
    tasks_sync(NULL);
    if (rehome)
        tasks_rehome();
    status_apply();
    clock_marks();
    DBG("%d panel(s), height %d\n", g_npanels, g_cfg.height);
    return G_SOURCE_REMOVE;
}

static void rebuild_later(void) {
    if (!g_rebuild_id)
        g_rebuild_id = g_timeout_add(300, panels_rebuild, NULL);
}

static void on_monitors_changed(void) { rebuild_later(); }

/* ---------- theme ---------- */

static void theme_rgba(GtkStyleContext *ctx, const char *name,
                       const char *def, GdkRGBA *c) {
    char *n = g_strconcat("theme_", name, NULL);
    if (!gtk_style_context_lookup_color(ctx, n, c)
        && !gtk_style_context_lookup_color(ctx, name, c))
        gdk_rgba_parse(c, def);
    g_free(n);
}

static gboolean theme_css(gpointer u) {
    (void)u;
    GtkWidget *probe = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkStyleContext *ctx = gtk_widget_get_style_context(probe);
    GdkRGBA bg, fg, ac;
    theme_rgba(ctx, "bg_color", "#14161a", &bg);
    theme_rgba(ctx, "fg_color", "#eeeeee", &fg);
    theme_rgba(ctx, "selected_bg_color", "#e8762b", &ac);
    g_accent = ac;
    g_fgc = fg;
    g_bgc = bg;
    gtk_widget_destroy(probe);
    int br = bg.red * 255, bgg = bg.green * 255, bb = bg.blue * 255;
    int r = fg.red * 255, g = fg.green * 255, b = fg.blue * 255;
    int ar = ac.red * 255, ag = ac.green * 255, ab = ac.blue * 255;
    int oa = (int)(panel_opacity_alpha(g_cfg.opacity) * 1000 + 0.5);
    char *panel_bg = panel_uses_alpha()
        ? g_strdup_printf("#cocon-panel { background: rgba(%d,%d,%d,%d.%03d); }",
                          br, bgg, bb, oa / 1000, oa % 1000)
        : g_strdup("#cocon-panel { background: transparent; }");
    char *css = g_strdup_printf(
        "%s"
        "#cocon-panel, #cocon-panel label { color: rgb(%d,%d,%d); }"
        "#cocon-panel button:hover { background: rgba(%d,%d,%d,0.10); }"
        "#cocon-panel button.task.active { background: rgba(%d,%d,%d,0.16); }"
        "#cocon-panel button.task.minimized label { color: rgba(%d,%d,%d,0.55); }"
        "#cocon-panel button.task.urgent { background: rgba(%d,%d,%d,0.55); }"
        "#cocon-panel button.desk { background: rgba(%d,%d,%d,0.35); }"
        "#cocon-panel button.desk.current { background: rgb(%d,%d,%d); min-width: 18px; }"
        "#cocon-panel-cal { background: rgb(%d,%d,%d); border: 1px solid rgba(%d,%d,%d,0.15); border-radius: %dpx; }"
        "#cocon-panel-cal .day.today { background: rgb(%d,%d,%d); color: #ffffff; }"
        "#cocon-panel-cal .day.other, #cocon-panel-cal .week,"
        " #cocon-panel-cal .wday { color: rgba(%d,%d,%d,0.45); }"
        "#cocon-notif { background: rgb(%d,%d,%d); border: 1px solid rgba(%d,%d,%d,0.18); border-radius: %dpx; }"
        "#cocon-notif label { color: rgb(%d,%d,%d); }"
        "#cocon-panel-cal .hist-item { background: rgba(%d,%d,%d,0.06); border-radius: 8px; }"
        "#cocon-panel-cal .hist-item:hover { background: rgba(%d,%d,%d,0.10); }"
        "#cocon-notif.critical { border-left: 4px solid #e01b24; }",
        panel_bg, r, g, b, r, g, b, r, g, b, r, g, b, ar, ag, ab,
        r, g, b, ar, ag, ab,
        br, bgg, bb, r, g, b, g_radius,
        ar, ag, ab, r, g, b,
        br, bgg, bb, r, g, b, g_radius, r, g, b, r, g, b, r, g, b);
    gtk_css_provider_load_from_data(g_theme_css, css, -1, NULL);
    g_free(css);
    g_free(panel_bg);
    panels_bg_refresh();
    flat_reload();
    return G_SOURCE_REMOVE;
}

static void on_theme_changed(GObject *o, GParamSpec *ps, gpointer u) {
    (void)o; (void)ps; (void)u;
    g_idle_add(theme_css, NULL);
}

static void css_init(void) {
    GdkScreen *s = gdk_screen_get_default();
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "#cocon-panel button { padding: 0 6px; margin: 2px 1px; min-height: 0;"
        " border: none; box-shadow: none; background: none; border-radius: 6px; }"
        "#cocon-panel button.task { padding: 0 8px; }"
        "#cocon-panel .desks { margin: 0 6px; }"
        "#cocon-panel button.desk { min-width: 8px; min-height: 8px; padding: 0;"
        " margin: 0 3px; border-radius: 99px; }"
        "#cocon-panel button.clock { padding: 0 12px; }"
        "#cocon-panel button.clock.right { padding: 0 8px; }"
        "#cocon-panel button.status { padding: 0 10px; }"
        "#cocon-panel button.update { padding: 0 4px; }"
        "#cocon-panel label.low { color: #e01b24; font-weight: bold; }"
        "label.tip-title { font-weight: bold; font-size: 105%; }"
        "label.tip-sub, label.tip-hint { font-size: 90%; opacity: 0.7; }"
        "#cocon-panel-cal .cal-wday { font-size: 90%; opacity: 0.7; }"
        "#cocon-panel-cal .cal-date { font-size: 140%; font-weight: bold; }"
        "#cocon-panel-cal .cal-title { font-weight: bold; }"
        "#cocon-panel-cal .day, #cocon-panel-cal .wday, #cocon-panel-cal .week"
        " { min-width: 36px; min-height: 32px; border-radius: 99px; }"
        "#cocon-panel-cal .wday, #cocon-panel-cal .week { font-size: 85%; }"
        "#cocon-panel-cal .day.today { font-weight: bold; }"
        "label.notif-app { font-size: 85%; opacity: 0.7; }"
        "label.notif-summary { font-weight: bold; }"
        "label.notif-body { opacity: 0.9; }"
        "button.notif-close { padding: 0; min-width: 20px; min-height: 20px; }"
        ".hist-empty { opacity: 0.45; }",
        -1, NULL);
    gtk_style_context_add_provider_for_screen(s, GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    g_theme_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(s, GTK_STYLE_PROVIDER(g_theme_css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    theme_css(NULL);
    g_signal_connect(gtk_settings_get_default(), "notify::gtk-theme-name",
                     G_CALLBACK(on_theme_changed), NULL);
    g_signal_connect_swapped(gtk_icon_theme_get_default(), "changed",
                             G_CALLBACK(flat_reload), NULL);
}

/* ---------- config watch ---------- */

static void reload(void) {
    config_load();
    /* icon-size may have changed: re-read the pixmaps at the new target */
    for (GList *l = g_snis; l; l = l->next)
        sni_fetch(l->data);
    theme_css(NULL);
    rebuild_later();
}

static void on_conf_changed(GFileMonitor *m, GFile *f, GFile *o,
                            GFileMonitorEvent ev, gpointer u) {
    (void)m; (void)f; (void)o; (void)u;
    if (ev == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT || ev == G_FILE_MONITOR_EVENT_DELETED
        || ev == G_FILE_MONITOR_EVENT_CREATED || ev == G_FILE_MONITOR_EVENT_MOVED_IN)
        reload();
}

static void conf_watch(void) {
    char *path = user_conf();
    const char *paths[2] = { path, SYS_CONF };
    for (int i = 0; i < 2; i++) {
        GFile *f = g_file_new_for_path(paths[i]);
        g_conf_mon[i] = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
        if (g_conf_mon[i])
            g_signal_connect(g_conf_mon[i], "changed", G_CALLBACK(on_conf_changed), NULL);
        g_object_unref(f);
    }
    g_free(path);
}

/* ---------- application ---------- */

/* An Cocon session started before cocon-panel runs lxpanel up there:
 * starting cocon-panel replaces it at once (lxpanelctl talks to the
 * lxpanel of this display only). The tray follows when lxpanel's goes
 * away. Other sessions (LXDE) keep their lxpanel. */
static void lxpanel_stop(void) {
    const char *de = g_getenv("XDG_CURRENT_DESKTOP");
    if (!de || !strstr(de, "Cocon") || !proc_running("lxpanel")) return;
    DBG("stopping lxpanel\n");
    g_spawn_command_line_async("lxpanelctl exit", NULL);
}

static void on_composited_changed(GdkScreen *s, gpointer u) {
    (void)u;
    g_composited = gdk_screen_is_composited(s);
    theme_css(NULL);
    rebuild_later();
}

static void on_startup(GApplication *app, gpointer u) {
    (void)u;
    g_unsetenv("GDK_GL");   /* read by gtk_init, not for launched apps */
    GdkDisplay *d = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(d)) {
        g_printerr("cocon-panel: X11 only for now\n");
        return;
    }
    g_xdpy = gdk_x11_display_get_xdisplay(d);
    g_root = DefaultRootWindow(g_xdpy);
    A_CLIENT_LIST = xa("_NET_CLIENT_LIST");
    A_ACTIVE = xa("_NET_ACTIVE_WINDOW");
    A_CUR_DESK = xa("_NET_CURRENT_DESKTOP");
    A_NUM_DESKS = xa("_NET_NUMBER_OF_DESKTOPS");
    A_WM_NAME = xa("_NET_WM_NAME");
    A_WM_ICON = xa("_NET_WM_ICON");
    A_WM_STATE = xa("_NET_WM_STATE");
    A_WM_DESKTOP = xa("_NET_WM_DESKTOP");
    A_UTF8 = xa("UTF8_STRING");
    A_ROOTPMAP = xa("_XROOTPMAP_ID");
    A_ESETROOT = xa("ESETROOT_PMAP_ID");

    g_application_hold(app);          /* a daemon: never quit on window count */
    GdkScreen *scr = gdk_screen_get_default();
    g_composited = gdk_screen_is_composited(scr);
    config_load();
    css_init();
    conf_watch();
    updates_watch();

    GdkWindow *root = gdk_get_default_root_window();
    gdk_window_set_events(root, gdk_window_get_events(root) | GDK_PROPERTY_CHANGE_MASK);
    gdk_window_add_filter(NULL, xfilter, NULL);
    g_signal_connect(d, "monitor-added", G_CALLBACK(on_monitors_changed), NULL);
    g_signal_connect(d, "monitor-removed", G_CALLBACK(on_monitors_changed), NULL);
    g_signal_connect(gdk_screen_get_default(), "size-changed",
                     G_CALLBACK(on_monitors_changed), NULL);
    g_signal_connect(scr, "composited-changed",
                     G_CALLBACK(on_composited_changed), NULL);
    lxpanel_stop();
    panels_rebuild(NULL);
    status_start();
    notif_start(app);
    sni_start(app);
}

static void on_activate(GApplication *app, gpointer u) {
    (void)app; (void)u;
}

static gint on_cmdline(GApplication *app, GApplicationCommandLine *cl, gpointer u) {
    (void)u;
    int argc;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--quit") || !strcmp(argv[i], "-q"))
            g_application_quit(app);
        else if (!strcmp(argv[i], "--reload"))
            reload();
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h"))
            g_application_command_line_print(cl,
                "Usage: cocon-panel [--reload|--quit]\n");
    }
    g_strfreev(argv);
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
    /* the window list and struts are X11: never pick a Wayland backend */
    gdk_set_allowed_backends("x11");
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    g_debug = getenv("COCON_PANEL_DEBUG") != NULL;

    g_app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g_app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(g_app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(g_app, "command-line", G_CALLBACK(on_cmdline), NULL);
    int st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    return st;
}
