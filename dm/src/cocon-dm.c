/* cocon-dm — simple display manager for SliTaz (replaces slim).
 *
 * - One binary, two roles. The daemon (root, started by
 *   /etc/init.d/cocon-dm) runs the X server, checks passwords against
 *   /etc/shadow (SliTaz has no PAM) and starts the session as the user.
 *   The greeter (`--greeter`) is the GTK window on that X server: it only
 *   sends user, session and password over a socket pair and waits for
 *   "ok" or "fail", so it can later run unprivileged.
 * - No theme, no image: the window uses the GTK theme colors (SliTaz-Dark
 *   by default), a clock, the user's ~/.face (PNG) or initial in a circle.
 * - Sessions: /usr/share/xsessions/ (X11, started through ~/.xinitrc
 *   like slim when it exists) and /usr/share/wayland-sessions/ (X is
 *   stopped, the compositor gets the VT, seatd is started if needed).
 * - Autologin once per boot (live ISOs), last user and session remembered
 *   in /var/lib/cocon-dm/state.
 *
 * Usage: cocon-dm [-d] [--config FILE]   daemon (root), -d = background
 *        cocon-dm --test                 greeter alone, prints the choice
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, xorg-server, xorg-xauth,
 * seatd (Wayland sessions only).
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <gdk/gdkx.h>
#include <X11/XKBlib.h>
#include <locale.h>
#include <crypt.h>
#include <shadow.h>
#include <pwd.h>
#include <grp.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <linux/vt.h>

#define CONF_FILE   "/etc/cocon/dm.conf"
#define STATE_DIR   "/var/lib/cocon-dm"
#define STATE_FILE  STATE_DIR "/state"
#define AUTH_FILE   "/var/run/cocon-dm.auth"
#define PID_FILE    "/var/run/cocon-dm.pid"
#define AUTOLOGGED  "/var/run/cocon-dm.autologged"
#define LOG_FILE    "/var/log/cocon-dm.log"

/* ---------- config and sessions (shared by both roles) ---------- */

static struct {
    char *display, *xserver, *xserver_args;
    int vt;
    char *autologin_user, *autologin_session, *default_session;
    char *session_start, *poweroff, *reboot;
    char *xsessions, *wayland_sessions;
    int numlock;    /* 1 on, 0 off, -1 left as the X server starts */
} conf;

static char *conf_str(GKeyFile *kf, const char *key, const char *def) {
    char *s = g_key_file_get_string(kf, "dm", key, NULL);
    if (s)
        g_strstrip(s);
    if (!s || !*s) {
        g_free(s);
        return def ? g_strdup(def) : NULL;
    }
    return s;
}

static void conf_load(const char *path) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL);
    conf.display = conf_str(kf, "display", ":0");
    conf.xserver = conf_str(kf, "xserver", "/usr/bin/Xorg");
    conf.xserver_args = conf_str(kf, "xserver-args", "-nolisten tcp");
    char *vt = conf_str(kf, "vt", "7");
    conf.vt = atoi(vt);
    g_free(vt);
    conf.autologin_user = conf_str(kf, "autologin-user", NULL);
    conf.autologin_session = conf_str(kf, "autologin-session", NULL);
    conf.default_session = conf_str(kf, "default-session", NULL);
    conf.session_start = conf_str(kf, "session-start", NULL);
    conf.poweroff = conf_str(kf, "poweroff", "/sbin/poweroff");
    conf.reboot = conf_str(kf, "reboot", "/sbin/reboot");
    conf.xsessions = conf_str(kf, "xsessions", "/usr/share/xsessions");
    conf.wayland_sessions = conf_str(kf, "wayland-sessions",
                                     "/usr/share/wayland-sessions");
    char *nl = conf_str(kf, "numlock", NULL);
    conf.numlock = nl ? atoi(nl) != 0 : -1;
    g_free(nl);
    g_key_file_free(kf);
}

typedef struct {
    char *id;       /* "x11/openbox", "wayland/labwc" */
    char *name;
    char *exec;
    gboolean wayland;
} Session;

static GPtrArray *sessions;

static gint session_cmp(gconstpointer a, gconstpointer b) {
    const Session *x = *(Session **)a, *y = *(Session **)b;
    if (x->wayland != y->wayland)
        return x->wayland - y->wayland;   /* X11 first */
    return g_utf8_collate(x->name, y->name);
}

static void sessions_scan(const char *dir, gboolean wayland) {
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *f;
    while (d && (f = g_dir_read_name(d))) {
        if (!g_str_has_suffix(f, ".desktop"))
            continue;
        char *p = g_build_filename(dir, f, NULL);
        GKeyFile *kf = g_key_file_new();
        const char *g = G_KEY_FILE_DESKTOP_GROUP;
        if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL)
            && !g_key_file_get_boolean(kf, g, "Hidden", NULL)
            && !g_key_file_get_boolean(kf, g, "NoDisplay", NULL)) {
            char *exec = g_key_file_get_string(kf, g, "Exec", NULL);
            char *try = g_key_file_get_string(kf, g, "TryExec", NULL);
            char *found = try ? g_find_program_in_path(try) : NULL;
            if (exec && *exec && (!try || found)) {
                Session *s = g_new0(Session, 1);
                char *base = g_strndup(f, strlen(f) - 8);
                s->id = g_strdup_printf("%s/%s", wayland ? "wayland" : "x11", base);
                s->name = g_key_file_get_locale_string(kf, g, "Name", NULL, NULL);
                if (!s->name)
                    s->name = g_strdup(base);
                s->exec = exec;
                s->wayland = wayland;
                exec = NULL;
                g_free(base);
                g_ptr_array_add(sessions, s);
            }
            g_free(exec);
            g_free(try);
            g_free(found);
        }
        g_key_file_free(kf);
        g_free(p);
    }
    if (d)
        g_dir_close(d);
}

static void session_free(gpointer p) {
    Session *s = p;
    g_free(s->id);
    g_free(s->name);
    g_free(s->exec);
    g_free(s);
}

/* called again by the daemon before each login: sessions installed
 * after boot (xfce4...) are offered by the greeter, so must be known */
static void sessions_load(void) {
    if (sessions)
        g_ptr_array_free(sessions, TRUE);
    sessions = g_ptr_array_new_with_free_func(session_free);
    sessions_scan(conf.xsessions, FALSE);
    sessions_scan(conf.wayland_sessions, TRUE);
    g_ptr_array_sort(sessions, session_cmp);
}

static Session *session_find(const char *id) {
    for (guint i = 0; id && i < sessions->len; i++) {
        Session *s = sessions->pdata[i];
        /* a bare name ("openbox") also matches, handy in dm.conf */
        if (!strcmp(s->id, id) || !g_ascii_strcasecmp(strchr(s->id, '/') + 1, id))
            return s;
    }
    return NULL;
}

/* last user and session, written by the daemon after a login */
static char *state_get(const char *key) {
    GKeyFile *kf = g_key_file_new();
    char *v = NULL;
    if (g_key_file_load_from_file(kf, STATE_FILE, G_KEY_FILE_NONE, NULL))
        v = g_key_file_get_string(kf, "last", key, NULL);
    g_key_file_free(kf);
    return v;
}

static void state_save(const char *user, const char *session) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_string(kf, "last", "user", user);
    g_key_file_set_string(kf, "last", "session", session);
    g_mkdir_with_parents(STATE_DIR, 0755);
    g_key_file_save_to_file(kf, STATE_FILE, NULL);
    g_key_file_free(kf);
}

/* ---------- greeter ---------- */

typedef struct {
    GtkWidget *win, *clock, *date, *avatar, *avatar_img, *user, *pass, *msg;
    GtkWidget *session, *session_name, *session_list;
    const char *sid;    /* chosen session id */
    FILE *io;           /* socket to the daemon, NULL in --test */
    char *avatar_user;  /* user whose face is shown, not looked up again */
} Greeter;

/* Themes name their colors theme_bg_color (Adwaita) or bg_color (older
 * ones, SliTaz-Dark): look both up and write the CSS with real values. */
static char *theme_color(GtkStyleContext *ctx, const char *name, const char *def) {
    GdkRGBA c;
    char *n = g_strconcat("theme_", name, NULL);
    gboolean ok = gtk_style_context_lookup_color(ctx, n, &c)
                  || gtk_style_context_lookup_color(ctx, name, &c);
    g_free(n);
    if (!ok)
        gdk_rgba_parse(&c, def);
    return gdk_rgba_to_string(&c);
}

static void greeter_css(GtkWidget *win) {
    GtkStyleContext *ctx = gtk_widget_get_style_context(win);
    char *bg = theme_color(ctx, "bg_color", "#1c1e22");
    char *fg = theme_color(ctx, "fg_color", "#e6e8ed");
    char *base = theme_color(ctx, "base_color", "#15171b");
    char *sbg = theme_color(ctx, "selected_bg_color", "#fcaf3e");
    char *sfg = theme_color(ctx, "selected_fg_color", "#1a1c20");
    char *css = g_strdup_printf(
        "#cocon-dm { background-color: %s; }\n"
        "#cocon-dm .clock { font-size: 76px; font-weight: 300; }\n"
        "#cocon-dm .date { font-size: 17px; opacity: 0.7; }\n"
        "#cocon-dm .card { background-color: %s; border-radius: 18px;"
        "  border: 1px solid alpha(%s, 0.08); padding: 28px 34px;"
        "  box-shadow: 0 10px 36px alpha(black, 0.28); }\n"
        "#cocon-dm .avatar { background-color: %s; color: %s; border-radius: 48px;"
        "  min-width: 88px; min-height: 88px; font-size: 38px; font-weight: bold; }\n"
        "#cocon-dm entry { min-height: 38px; border-radius: 10px; }\n"
        "#cocon-dm combobox .linked > entry { border-radius: 10px 0 0 10px; }\n"
        "#cocon-dm combobox .linked > button { border-radius: 0 10px 10px 0; }\n"
        "#cocon-dm .error { color: #e5534b; }\n"
        "#cocon-dm .pill { border-radius: 18px; padding: 6px 14px;"
        "  background-image: none; background-color: alpha(%s, 0.06);"
        "  border: 1px solid alpha(%s, 0.10); }\n"
        "#cocon-dm .pill:hover { background-color: alpha(%s, 0.14); }\n"
        "#cocon-dm .pill.poweroff:hover { background-color: alpha(#e5534b, 0.30);"
        "  border-color: alpha(#e5534b, 0.50); }\n",
        bg, base, fg, sbg, sfg, fg, fg, fg);
    GtkCssProvider *p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_free(css);
    g_free(bg);
    g_free(fg);
    g_free(base);
    g_free(sbg);
    g_free(sfg);
}

static gboolean clock_tick(gpointer data) {
    Greeter *g = data;
    GDateTime *now = g_date_time_new_now_local();
    char *t = g_date_time_format(now, "%H:%M");
    /* strftime: day and month names from the glibc locale, glib's %B
     * needs its own glib20.mo catalog that the ISO does not ship */
    char d[128];
    time_t s = time(NULL);
    /* TRANSLATORS: login screen date, strftime format (order of weekday, day, month). xgettext:no-c-format */
    if (!strftime(d, sizeof(d), _("%A %-d %B"), localtime(&s)))
        d[0] = '\0';
    gtk_label_set_text(GTK_LABEL(g->clock), t);
    gtk_label_set_text(GTK_LABEL(g->date), d);
    g_free(t);
    g_date_time_unref(now);
    return G_SOURCE_CONTINUE;
}

#define AVATAR_SIZE 88

static char *greeter_user(Greeter *g) {
    GtkWidget *e = gtk_bin_get_child(GTK_BIN(g->user));
    return g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(e))));
}

static GdkPixbuf *pixbuf_round(GdkPixbuf *src) {
    int w = gdk_pixbuf_get_width(src), h = gdk_pixbuf_get_height(src);
    int s = w < h ? w : h;
    int sx = (w - s) / 2, sy = (h - s) / 2;
    GdkPixbuf *dst = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, s, s);
    gdk_pixbuf_fill(dst, 0x00000000);
    guchar *p = gdk_pixbuf_get_pixels(dst);
    guchar *q = gdk_pixbuf_get_pixels(src);
    int rs = gdk_pixbuf_get_rowstride(dst), rq = gdk_pixbuf_get_rowstride(src);
    int nc = gdk_pixbuf_get_n_channels(dst), nq = gdk_pixbuf_get_n_channels(src);
    gboolean hq = gdk_pixbuf_get_has_alpha(src);
    double r = s / 2.0, cx = r - 0.5, cy = r - 0.5;
    for (int y = 0; y < s; y++) {
        for (int x = 0; x < s; x++) {
            double dx = x - cx, dy = y - cy;
            guchar *dp = p + y * rs + x * nc;
            guchar *sp = q + (y + sy) * rq + (x + sx) * nq;
            dp[0] = sp[0];
            dp[1] = sp[1];
            dp[2] = sp[2];
            dp[3] = (dx * dx + dy * dy <= r * r) ? (hq ? sp[3] : 255) : 0;
        }
    }
    return dst;
}

/* The greeter runs as root: ~/.face is opened without following a link,
 * must be a regular file owned by the user, under 1 MB, a PNG of at most
 * 4096x4096 (IHDR read here), decoded by the PNG loader only. */
#define FACE_MAX (1024 * 1024)

static guchar *face_read(const char *path, uid_t uid, gsize *len) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    struct stat st;
    guchar *buf = NULL;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == uid
        && st.st_size > 24 && st.st_size <= FACE_MAX) {
        buf = g_malloc(st.st_size);
        gsize n = 0;
        ssize_t r;
        while (n < (gsize)st.st_size
               && (r = read(fd, buf + n, st.st_size - n)) > 0)
            n += r;
        *len = n;
    }
    close(fd);
    return buf;
}

static void face_size(GdkPixbufLoader *l, int w, int h, gpointer data) {
    int size = GPOINTER_TO_INT(data), nw, nh;
    if (w < h) { nw = size; nh = (int)((double)h * size / w + 0.5); }
    else { nh = size; nw = (int)((double)w * size / h + 0.5); }
    gdk_pixbuf_loader_set_size(l, MIN(MAX(nw, 1), size * 2),
                               MIN(MAX(nh, 1), size * 2));
}

static GdkPixbuf *load_user_face(const char *user, int size) {
    struct passwd *pw = getpwnam(user);
    if (!pw || !pw->pw_dir)
        return NULL;
    const char *names[] = { ".face", ".face.icon", NULL };
    guchar *buf = NULL;
    gsize len = 0;
    for (int i = 0; names[i] && !buf; i++) {
        char *path = g_build_filename(pw->pw_dir, names[i], NULL);
        buf = face_read(path, pw->pw_uid, &len);
        g_free(path);
    }
    if (!buf)
        return NULL;
    static const guchar sig[] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    guint32 w = 0, h = 0;
    if (len > 24 && !memcmp(buf, sig, 8) && !memcmp(buf + 12, "IHDR", 4)) {
        w = (guint32)buf[16] << 24 | buf[17] << 16 | buf[18] << 8 | buf[19];
        h = (guint32)buf[20] << 24 | buf[21] << 16 | buf[22] << 8 | buf[23];
    }
    GdkPixbuf *round = NULL;
    GdkPixbufLoader *l = w && h && w <= 4096 && h <= 4096
        ? gdk_pixbuf_loader_new_with_type("png", NULL) : NULL;
    if (l) {
        g_signal_connect(l, "size-prepared", G_CALLBACK(face_size),
                         GINT_TO_POINTER(size));
        gboolean ok = gdk_pixbuf_loader_write(l, buf, len, NULL);
        ok = gdk_pixbuf_loader_close(l, NULL) && ok;
        GdkPixbuf *src = ok ? gdk_pixbuf_loader_get_pixbuf(l) : NULL;
        if (src)
            round = pixbuf_round(src);
        g_object_unref(l);
    }
    g_free(buf);
    return round;
}

static void user_changed(GtkComboBox *c, Greeter *g) {
    /* a name picked from the list comes in selected: drop the highlight */
    if (gtk_combo_box_get_active(GTK_COMBO_BOX(g->user)) >= 0)
        gtk_editable_set_position(GTK_EDITABLE(gtk_bin_get_child(GTK_BIN(g->user))), -1);
    (void)c;
    char *u = greeter_user(g);
    char *up = *u ? g_utf8_strup(u, g_utf8_next_char(u) - u) : g_strdup("?");
    gtk_label_set_text(GTK_LABEL(g->avatar), up);
    g_free(up);
    if (g->avatar_user && !strcmp(g->avatar_user, u)) {
        g_free(u);
        return;
    }
    g_free(g->avatar_user);
    g->avatar_user = g_strdup(u);
    GdkPixbuf *face = load_user_face(u, AVATAR_SIZE);
    if (face) {
        gtk_image_set_from_pixbuf(GTK_IMAGE(g->avatar_img), face);
        g_object_unref(face);
        gtk_widget_show(g->avatar_img);
        gtk_widget_hide(g->avatar);
    } else {
        gtk_image_clear(GTK_IMAGE(g->avatar_img));
        gtk_widget_hide(g->avatar_img);
        gtk_widget_show(g->avatar);
    }
    g_free(u);
}

static void greeter_message(Greeter *g, const char *text) {
    gtk_label_set_text(GTK_LABEL(g->msg), text ? text : "");
}

static void power(GtkButton *b, Greeter *g) {
    const char *what = g_object_get_data(G_OBJECT(b), "cocon-dm-power");
    if (g->io) {
        fprintf(g->io, "%s\n", what);
        fflush(g->io);
    } else {
        printf("%s\n", what);
    }
    gtk_main_quit();
}

static void submit(Greeter *g) {
    char *user = greeter_user(g);
    const char *pass = gtk_entry_get_text(GTK_ENTRY(g->pass));
    const char *sid = g->sid;
    if (!*user || strchr(user, '\n')) {
        greeter_message(g, _("Enter a user name"));
        gtk_widget_grab_focus(g->user);
        g_free(user);
        return;
    }
    if (strchr(pass, '\n')) {
        greeter_message(g, _("Wrong password"));
        g_free(user);
        return;
    }
    if (!g->io) {   /* --test: no authentication */
        printf("login %s %s\n", user, sid ? sid : "-");
        g_free(user);
        gtk_main_quit();
        return;
    }
    greeter_message(g, _("Checking…"));
    gtk_widget_set_sensitive(g->pass, FALSE);
    while (gtk_events_pending())
        gtk_main_iteration();
    fprintf(g->io, "login\n%s\n%s\n%s\n", user, sid ? sid : "", pass);
    fflush(g->io);
    char reply[16] = "";
    if (!fgets(reply, sizeof reply, g->io) || !strcmp(reply, "ok\n")) {
        gtk_main_quit();    /* daemon gone or logged in */
    } else {
        greeter_message(g, _("Wrong password"));
        gtk_entry_set_text(GTK_ENTRY(g->pass), "");
        gtk_widget_set_sensitive(g->pass, TRUE);
        gtk_widget_grab_focus(g->pass);
    }
    g_free(user);
}

static void pass_activate(GtkEntry *e, Greeter *g) {
    (void)e;
    submit(g);
}

static void pass_icon(GtkEntry *e, GtkEntryIconPosition pos, GdkEvent *ev, Greeter *g) {
    (void)e;
    (void)pos;
    (void)ev;
    submit(g);
}

static void user_activate(GtkEntry *e, Greeter *g) {
    (void)e;
    gtk_widget_grab_focus(g->pass);
}

static gboolean key_press(GtkWidget *w, GdkEventKey *ev, Greeter *g) {
    (void)w;
    if (ev->keyval == GDK_KEY_Escape) {
        gtk_entry_set_text(GTK_ENTRY(g->pass), "");
        greeter_message(g, NULL);
        return TRUE;
    }
    return FALSE;
}

static char *session_label(Session *s) {
    return s->wayland ? g_strdup_printf("%s (Wayland)", s->name)
                      : g_strdup(s->name);
}

static void session_pick(Greeter *g, Session *s) {
    char *label = session_label(s);
    g->sid = s->id;
    gtk_label_set_text(GTK_LABEL(g->session_name), label);
    g_free(label);
    for (guint i = 0; i < sessions->len; i++)
        if (sessions->pdata[i] == s)
            gtk_list_box_select_row(GTK_LIST_BOX(g->session_list),
                gtk_list_box_get_row_at_index(GTK_LIST_BOX(g->session_list), i));
}

static void session_row(GtkListBox *l, GtkListBoxRow *row, Greeter *g) {
    (void)l;
    session_pick(g, sessions->pdata[gtk_list_box_row_get_index(row)]);
    gtk_popover_popdown(GTK_POPOVER(gtk_menu_button_get_popover(
        GTK_MENU_BUTTON(g->session))));
    gtk_widget_grab_focus(g->pass);
}

/* The bar sits on the screen bottom: a combo box would pop its list
 * over itself and push the next entries off screen, a popover opens up. */
static GtkWidget *session_button(Greeter *g) {
    GtkWidget *b = gtk_menu_button_new();
    gtk_menu_button_set_direction(GTK_MENU_BUTTON(b), GTK_ARROW_UP);
    gtk_widget_set_tooltip_text(b, _("Session"));
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "pill");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(box), gtk_image_new_from_icon_name(
        "video-display-symbolic", GTK_ICON_SIZE_BUTTON), FALSE, FALSE, 0);
    g->session_name = gtk_label_new(NULL);
    gtk_box_pack_start(GTK_BOX(box), g->session_name, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_image_new_from_icon_name(
        "pan-up-symbolic", GTK_ICON_SIZE_BUTTON), FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), box);

    g->session_list = gtk_list_box_new();
    for (guint i = 0; i < sessions->len; i++) {
        char *label = session_label(sessions->pdata[i]);
        GtkWidget *l = gtk_label_new(label);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        g_object_set(l, "margin", 8, "margin-start", 12, "margin-end", 24, NULL);
        gtk_list_box_insert(GTK_LIST_BOX(g->session_list), l, -1);
        g_free(label);
    }
    g_signal_connect(g->session_list, "row-activated", G_CALLBACK(session_row), g);
    GtkWidget *pop = gtk_popover_new(b);
    g_object_set(g->session_list, "margin", 6, NULL);
    gtk_container_add(GTK_CONTAINER(pop), g->session_list);
    gtk_widget_show_all(g->session_list);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(b), pop);
    return b;
}

/* icon and text: the two power icons look alike in most themes */
static GtkWidget *power_button(Greeter *g, const char *icon, const char *text,
                               const char *what) {
    GtkWidget *b = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(box), gtk_image_new_from_icon_name(icon,
                       GTK_ICON_SIZE_BUTTON), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(text), FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), box);
    GtkStyleContext *sc = gtk_widget_get_style_context(b);
    gtk_style_context_add_class(sc, "pill");
    gtk_style_context_add_class(sc, what);
    gtk_widget_set_focus_on_click(b, FALSE);
    g_object_set_data(G_OBJECT(b), "cocon-dm-power", (gpointer)what);
    g_signal_connect(b, "clicked", G_CALLBACK(power), g);
    return b;
}

/* regular accounts: uid 1000-59999 with a real shell */
static void fill_users(GtkComboBoxText *c) {
    struct passwd *pw;
    setpwent();
    while ((pw = getpwent())) {
        if (pw->pw_uid < 1000 || pw->pw_uid >= 60000 || !pw->pw_shell
            || g_str_has_suffix(pw->pw_shell, "nologin")
            || g_str_has_suffix(pw->pw_shell, "false"))
            continue;
        gtk_combo_box_text_append(c, pw->pw_name, pw->pw_name);
    }
    endpwent();
}

/* Num Lock for the password and, the X server staying up, for the X11
 * session after it (dm.conf numlock=, as in lxdm). Not on a laptop with
 * the keypad on its letters. */
static void numlock_set(void) {
    GdkDisplay *d = gdk_display_get_default();
    if (conf.numlock < 0 || !GDK_IS_X11_DISPLAY(d))
        return;
    Display *x = gdk_x11_display_get_xdisplay(d);
    unsigned int mask = XkbKeysymToModifiers(x, XK_Num_Lock);
    if (mask)
        XkbLockModifiers(x, XkbUseCoreKbd, mask, conf.numlock ? mask : 0);
    XFlush(x);
}

static int greeter_main(int fd) {
    Greeter g = { 0 };
    if (fd >= 0)
        g.io = fdopen(fd, "r+");
    signal(SIGPIPE, SIG_IGN);
    gtk_init(NULL, NULL);
    numlock_set();
    sessions_load();

    /* no window manager here: cover the primary monitor by hand */
    GdkDisplay *dpy = gdk_display_get_default();
    GdkMonitor *mon = gdk_display_get_primary_monitor(dpy);
    if (!mon)
        mon = gdk_display_get_monitor(dpy, 0);
    GdkRectangle geo = { 0, 0, 1024, 768 };
    if (mon)
        gdk_monitor_get_geometry(mon, &geo);
    g.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(g.win, "cocon-dm");
    greeter_css(g.win);
    gtk_window_set_title(GTK_WINDOW(g.win), "cocon-dm");
    gtk_window_set_decorated(GTK_WINDOW(g.win), FALSE);
    gtk_window_move(GTK_WINDOW(g.win), geo.x, geo.y);
    gtk_window_set_default_size(GTK_WINDOW(g.win), geo.width, geo.height);
    g_signal_connect(g.win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(g.win, "key-press-event", G_CALLBACK(key_press), &g);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(g.win), root);

    /* center: clock, date, login card */
    GtkWidget *center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_valign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(center, TRUE);
    gtk_box_pack_start(GTK_BOX(root), center, TRUE, TRUE, 0);
    g.clock = gtk_label_new(NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(g.clock), "clock");
    g.date = gtk_label_new(NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(g.date), "date");
    gtk_widget_set_margin_bottom(g.date, 36);
    gtk_box_pack_start(GTK_BOX(center), g.clock, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(center), g.date, FALSE, FALSE, 0);

    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(card), "card");
    gtk_widget_set_size_request(card, 340, -1);
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(center), card, FALSE, FALSE, 0);

    g.avatar = gtk_label_new("?");
    gtk_style_context_add_class(gtk_widget_get_style_context(g.avatar), "avatar");
    gtk_widget_set_halign(g.avatar, GTK_ALIGN_CENTER);
    g.avatar_img = gtk_image_new();
    gtk_widget_set_halign(g.avatar_img, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(g.avatar_img, AVATAR_SIZE, AVATAR_SIZE);
    gtk_widget_set_no_show_all(g.avatar_img, TRUE);
    GtkWidget *avatar_box = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(avatar_box), g.avatar);
    gtk_overlay_add_overlay(GTK_OVERLAY(avatar_box), g.avatar_img);
    gtk_widget_set_halign(avatar_box, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_bottom(avatar_box, 6);
    gtk_box_pack_start(GTK_BOX(card), avatar_box, FALSE, FALSE, 0);

    g.user = gtk_combo_box_text_new_with_entry();
    fill_users(GTK_COMBO_BOX_TEXT(g.user));
    GtkWidget *ue = gtk_bin_get_child(GTK_BIN(g.user));
    gtk_entry_set_placeholder_text(GTK_ENTRY(ue), _("User"));
    gtk_entry_set_alignment(GTK_ENTRY(ue), 0.5);
    g_signal_connect(g.user, "changed", G_CALLBACK(user_changed), &g);
    g_signal_connect(ue, "activate", G_CALLBACK(user_activate), &g);
    gtk_box_pack_start(GTK_BOX(card), g.user, FALSE, FALSE, 0);

    g.pass = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(g.pass), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(g.pass), GTK_INPUT_PURPOSE_PASSWORD);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g.pass), _("Password"));
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(g.pass), GTK_ENTRY_ICON_SECONDARY,
                                      "go-next-symbolic");
    gtk_entry_set_icon_tooltip_text(GTK_ENTRY(g.pass), GTK_ENTRY_ICON_SECONDARY,
                                    _("Log in"));
    g_signal_connect(g.pass, "activate", G_CALLBACK(pass_activate), &g);
    g_signal_connect(g.pass, "icon-press", G_CALLBACK(pass_icon), &g);
    gtk_box_pack_start(GTK_BOX(card), g.pass, FALSE, FALSE, 0);

    g.msg = gtk_label_new(NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(g.msg), "error");
    gtk_box_pack_start(GTK_BOX(card), g.msg, FALSE, FALSE, 0);

    /* live system: the daemon found a user whose password is its name */
    const char *live = g_getenv("COCON_DM_LIVE");
    if (live && *live) {
        char *t = g_strdup_printf(_("Live system: user %s, password %s"), live, live);
        GtkWidget *l = gtk_label_new(t);
        g_free(t);
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
        gtk_box_pack_start(GTK_BOX(card), l, FALSE, FALSE, 0);
    }

    /* bottom bar: host on the left, session and power on the right */
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "bar");
    g_object_set(bar, "margin", 18, NULL);
    gtk_box_pack_end(GTK_BOX(root), bar, FALSE, FALSE, 0);
    GtkWidget *host = gtk_label_new(g_get_host_name());
    gtk_style_context_add_class(gtk_widget_get_style_context(host), "dim-label");
    gtk_box_pack_start(GTK_BOX(bar), host, FALSE, FALSE, 6);

    gtk_box_pack_end(GTK_BOX(bar), power_button(&g, "system-shutdown-symbolic",
                     _("Shut down"), "poweroff"), FALSE, FALSE, 4);
    gtk_box_pack_end(GTK_BOX(bar), power_button(&g, "system-reboot-symbolic",
                     _("Restart"), "reboot"), FALSE, FALSE, 4);
    g.session = session_button(&g);
    gtk_box_pack_end(GTK_BOX(bar), g.session, FALSE, FALSE, 4);

    /* preselect: last login, else dm.conf default, else the first one */
    char *lu = state_get("user"), *ls = state_get("session");
    Session *s = session_find(ls);
    if (!s)
        s = session_find(conf.default_session);
    if (!s && sessions->len)
        s = sessions->pdata[0];
    if (s)
        session_pick(&g, s);
    if (lu)
        gtk_entry_set_text(GTK_ENTRY(ue), lu);
    else
        gtk_combo_box_set_active(GTK_COMBO_BOX(g.user), 0);
    user_changed(NULL, &g);
    g_free(lu);
    g_free(ls);

    clock_tick(&g);
    g_timeout_add_seconds(1, clock_tick, &g);
    gtk_widget_show_all(g.win);
    /* the X root shows the X-shaped cursor without a window manager */
    gdk_window_set_cursor(gdk_get_default_root_window(),
        gdk_cursor_new_for_display(dpy, GDK_LEFT_PTR));
    gtk_window_present(GTK_WINDOW(g.win));
    gtk_widget_grab_focus(*gtk_entry_get_text(GTK_ENTRY(ue)) ? g.pass : ue);
    gtk_editable_set_position(GTK_EDITABLE(ue), -1);
    gtk_main();
    if (g.io)
        fclose(g.io);
    return 0;
}

/* ---------- daemon ---------- */

static pid_t x_pid, sess_pid;
static volatile sig_atomic_t x_ready;
static char cookie[33];

static void on_usr1(int sig) {
    (void)sig;
    x_ready = 1;
}

static void on_term(int sig) {
    (void)sig;
    if (sess_pid > 0)
        kill(-sess_pid, SIGTERM);
    if (x_pid > 0)
        kill(x_pid, SIGTERM);
    unlink(PID_FILE);
    _exit(0);
}

static void logmsg(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void logmsg(const char *fmt, ...) {
    va_list ap;
    time_t t = time(NULL);
    char ts[32];
    strftime(ts, sizeof ts, "%F %T", localtime(&t));
    fprintf(stderr, "%s cocon-dm: ", ts);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* run argv, wait for it; returns the exit status or -1 */
static int run_wait(char **argv) {
    pid_t p = fork();
    if (p == 0) {
        execv(argv[0], argv);
        _exit(127);
    }
    int st;
    if (p < 0 || waitpid(p, &st, 0) < 0)
        return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int xauth_add(const char *file) {
    close(open(file, O_WRONLY | O_CREAT, 0600));   /* else xauth warns */
    char *argv[] = { "/usr/bin/xauth", "-q", "-f", (char *)file, "add",
                     conf.display, ".", cookie, NULL };
    return run_wait(argv);
}

static void stop_x(void) {
    if (x_pid <= 0)
        return;
    kill(x_pid, SIGTERM);
    for (int i = 0; i < 50; i++) {
        if (waitpid(x_pid, NULL, WNOHANG) == x_pid) {
            x_pid = 0;
            return;
        }
        usleep(100000);
    }
    kill(x_pid, SIGKILL);
    waitpid(x_pid, NULL, 0);
    x_pid = 0;
}

static gboolean start_x(void) {
    unsigned char r[16];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0 || read(fd, r, sizeof r) != sizeof r) {
        logmsg("cannot read /dev/urandom");
        if (fd >= 0)
            close(fd);
        return FALSE;
    }
    close(fd);
    for (int i = 0; i < 16; i++)
        sprintf(cookie + 2 * i, "%02x", r[i]);
    unlink(AUTH_FILE);
    if (xauth_add(AUTH_FILE) != 0) {
        logmsg("xauth failed");
        return FALSE;
    }

    GPtrArray *av = g_ptr_array_new();
    g_ptr_array_add(av, conf.xserver);
    g_ptr_array_add(av, conf.display);
    char *vt = conf.vt > 0 ? g_strdup_printf("vt%d", conf.vt) : NULL;
    if (vt)
        g_ptr_array_add(av, vt);
    g_ptr_array_add(av, "-auth");
    g_ptr_array_add(av, AUTH_FILE);
    /* X resets when its last client leaves: the greeter quitting, then
     * setxkbmap in .xinitrc, each gave a black screen. Each session gets
     * a fresh server anyway (X restarts at logout). */
    g_ptr_array_add(av, "-noreset");
    char **extra = NULL;
    if (g_shell_parse_argv(conf.xserver_args, NULL, &extra, NULL))
        for (int i = 0; extra[i]; i++)
            g_ptr_array_add(av, extra[i]);
    g_ptr_array_add(av, NULL);

    /* the X server sends SIGUSR1 to its parent when ready, if it was
     * started with SIGUSR1 ignored */
    x_ready = 0;
    signal(SIGUSR1, on_usr1);
    x_pid = fork();
    if (x_pid == 0) {
        signal(SIGUSR1, SIG_IGN);
        setsid();
        /* Xorg has its own log, keep its chatter out of ours */
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 1);
            dup2(null, 2);
            close(null);
        }
        execv(conf.xserver, (char **)av->pdata);
        _exit(127);
    }
    g_ptr_array_free(av, TRUE);
    g_strfreev(extra);
    g_free(vt);
    for (int i = 0; i < 150 && !x_ready; i++) {
        if (waitpid(x_pid, NULL, WNOHANG) == x_pid) {
            logmsg("X server exited at start");
            x_pid = 0;
            return FALSE;
        }
        usleep(100000);
    }
    if (!x_ready) {
        logmsg("X server not ready after 15 s");
        stop_x();
        return FALSE;
    }
    return TRUE;
}

static gboolean check_password(const char *user, const char *pass) {
    struct passwd *pw = getpwnam(user);
    if (!pw)
        return FALSE;
    const char *hash = pw->pw_passwd;
    struct spwd *sp = getspnam(user);
    if (sp)
        hash = sp->sp_pwdp;
    if (!hash)
        return FALSE;
    if (!*hash)
        return TRUE;    /* no password set, like login(1) */
    if (hash[0] == '!' || hash[0] == '*')
        return FALSE;
    char *c = crypt(pass, hash);
    return c && !strcmp(c, hash);
}

/* Live system: / is the initramfs (rootfs or tmpfs), as in cocon-welcome */
static gboolean is_live(void) {
    char *buf = NULL;
    gboolean live = FALSE;
    if (!g_file_get_contents("/proc/mounts", &buf, NULL, NULL))
        return FALSE;
    char **lines = g_strsplit(buf, "\n", -1);
    for (char **l = lines; *l; l++) {
        char dev[256], mnt[256], type[64];
        if (sscanf(*l, "%255s %255s %63s", dev, mnt, type) == 3 &&
            strcmp(mnt, "/") == 0)
            live = strcmp(type, "rootfs") == 0 || strcmp(type, "tmpfs") == 0;
    }
    g_strfreev(lines);
    g_free(buf);
    return live;
}

/* bootopts.sh gives the live user its name as password (tux:tux): the
 * first user (uid 1000+) for which it is still true, NULL otherwise. */
static char *live_user(void) {
    char *name = NULL;
    struct passwd *pw;
    if (!is_live())
        return NULL;
    setpwent();
    while (!name && (pw = getpwent()))
        if (pw->pw_uid >= 1000 && pw->pw_uid < 65534)
            name = g_strdup(pw->pw_name);
    endpwent();
    if (name && !check_password(name, name))
        g_clear_pointer(&name, g_free);
    return name;
}

static char *self_exe;

static char *read_line(FILE *f) {
    char buf[1024];
    if (!fgets(buf, sizeof buf, f))
        return NULL;
    buf[strcspn(buf, "\n")] = '\0';
    return g_strdup(buf);
}

/* Greeter on the running X server. Returns "login", "poweroff",
 * "reboot" or NULL (greeter died); *user and *sid set on login. */
static char *run_greeter(char **user, char **sid) {
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0)
        return NULL;
    char *live = live_user();
    pid_t p = fork();
    if (p == 0) {
        close(sv[0]);
        if (live)
            setenv("COCON_DM_LIVE", live, 1);
        char fd[16];
        g_snprintf(fd, sizeof fd, "%d", sv[1]);
        g_mkdir_with_parents(STATE_DIR, 0755);
        setenv("HOME", STATE_DIR, 1);
        setenv("DISPLAY", conf.display, 1);
        setenv("XAUTHORITY", AUTH_FILE, 1);
        setenv("NO_AT_BRIDGE", "1", 1);
        execl(self_exe, "cocon-dm", "--greeter", "--fd", fd, NULL);
        _exit(127);
    }
    g_free(live);
    close(sv[1]);
    FILE *io = fdopen(sv[0], "r+");
    char *action = NULL, *cmd;
    while (!action && (cmd = read_line(io))) {
        if (!strcmp(cmd, "login")) {
            char *u = read_line(io), *s = read_line(io), *pw = read_line(io);
            if (u && s && pw && check_password(u, pw)) {
                fputs("ok\n", io);
                *user = u;
                *sid = s;
                u = s = NULL;
                action = g_strdup("login");
            } else {
                logmsg("failed login for %s", u ? u : "?");
                sleep(2);
                fputs("fail\n", io);
            }
            fflush(io);
            if (pw)
                memset(pw, 0, strlen(pw));
            g_free(u);
            g_free(s);
            g_free(pw);
        } else if (!strcmp(cmd, "poweroff") || !strcmp(cmd, "reboot")) {
            action = g_strdup(cmd);
        }
        g_free(cmd);
    }
    fclose(io);
    for (int i = 0; i < 30 && waitpid(p, NULL, WNOHANG) != p; i++)
        usleep(100000);
    kill(p, SIGKILL);
    waitpid(p, NULL, WNOHANG);
    return action;
}

/* Child side of a session: become the user and set a clean env. */
static void become_user(struct passwd *pw, Session *s, const char *rundir) {
    setsid();
    if (initgroups(pw->pw_name, pw->pw_gid) || setgid(pw->pw_gid)
        || setuid(pw->pw_uid)) {
        logmsg("cannot drop to %s", pw->pw_name);
        _exit(1);
    }
    clearenv();
    setenv("HOME", pw->pw_dir, 1);
    setenv("USER", pw->pw_name, 1);
    setenv("LOGNAME", pw->pw_name, 1);
    setenv("SHELL", pw->pw_shell, 1);
    setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
    setenv("XDG_RUNTIME_DIR", rundir, 1);
    setenv("XDG_SESSION_TYPE", s->wayland ? "wayland" : "x11", 1);
    setenv("XDG_SESSION_DESKTOP", strchr(s->id, '/') + 1, 1);
    setenv("XDG_SESSION_CLASS", "user", 1);
    setenv("XDG_SEAT", "seat0", 1);
    char vt[8];
    g_snprintf(vt, sizeof vt, "%d", conf.vt);
    setenv("XDG_VTNR", vt, 1);
    if (chdir(pw->pw_dir))
        (void)!chdir("/");
    /* session output, like ~/.xsession-errors */
    char *log = g_build_filename(pw->pw_dir, ".cache", NULL);
    g_mkdir_with_parents(log, 0700);
    g_free(log);
    log = g_build_filename(pw->pw_dir, ".cache", "cocon-dm-session.log", NULL);
    int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        dup2(fd, 1);
        dup2(fd, 2);
        close(fd);
    }
    g_free(log);
}

static char *runtime_dir(struct passwd *pw) {
    char *d = g_strdup_printf("/run/user/%u", (unsigned)pw->pw_uid);
    g_mkdir_with_parents("/run/user", 0755);
    mkdir(d, 0700);
    if (chown(d, pw->pw_uid, pw->pw_gid))
        logmsg("cannot chown %s", d);
    return d;
}

static void session_hook(void) {
    if (conf.session_start)
        g_spawn_command_line_async(conf.session_start, NULL);
}

/* wait for the session; an X server that dies takes the session down */
static void wait_session(gboolean with_x) {
    for (;;) {
        int st;
        pid_t p = waitpid(-1, &st, 0);
        if (p < 0 && errno != EINTR)
            break;
        if (p == sess_pid)
            break;
        if (with_x && p == x_pid) {
            logmsg("X server died, ending the session");
            x_pid = 0;
            kill(-sess_pid, SIGTERM);
        }
    }
    kill(-sess_pid, SIGTERM);   /* leftovers of the session group */
    sess_pid = 0;
}

static void run_x11(struct passwd *pw, Session *s) {
    char *rundir = runtime_dir(pw);
    session_hook();
    sess_pid = fork();
    if (sess_pid == 0) {
        become_user(pw, s, rundir);
        char *xa = g_build_filename(pw->pw_dir, ".Xauthority", NULL);
        setenv("DISPLAY", conf.display, 1);
        setenv("XAUTHORITY", xa, 1);
        xauth_add(xa);
        char *xinitrc = g_build_filename(pw->pw_dir, ".xinitrc", NULL);
        if (g_file_test(xinitrc, G_FILE_TEST_EXISTS))
            execl("/bin/sh", "sh", "-l", xinitrc, s->exec, NULL);
        char *cmd = g_strdup_printf("exec %s", s->exec);
        execl("/bin/sh", "sh", "-l", "-c", cmd, NULL);
        _exit(127);
    }
    logmsg("x11 session %s for %s, pid %d", s->id, pw->pw_name, sess_pid);
    wait_session(TRUE);
    g_free(rundir);
}

static void run_wayland(struct passwd *pw, Session *s) {
    char *rundir = runtime_dir(pw);
    char *tty = g_strdup_printf("/dev/tty%d", conf.vt);
    pid_t seatd = 0;
    /* compositors need a seat: start seatd for this user if none runs */
    if (!g_file_test("/run/seatd.sock", G_FILE_TEST_EXISTS)
        && g_file_test("/usr/bin/seatd", G_FILE_TEST_IS_EXECUTABLE)) {
        seatd = fork();
        if (seatd == 0) {
            execl("/usr/bin/seatd", "seatd", "-u", pw->pw_name, NULL);
            _exit(127);
        }
        for (int i = 0; i < 30 && !g_file_test("/run/seatd.sock", G_FILE_TEST_EXISTS); i++)
            usleep(100000);
    }
    if (chown(tty, pw->pw_uid, pw->pw_gid))
        logmsg("cannot chown %s", tty);
    session_hook();
    sess_pid = fork();
    if (sess_pid == 0) {
        setsid();
        int fd = open(tty, O_RDWR);
        if (fd >= 0) {
            ioctl(fd, TIOCSCTTY, 1);
            ioctl(fd, VT_ACTIVATE, conf.vt);
            ioctl(fd, VT_WAITACTIVE, conf.vt);
            dup2(fd, 0);
            close(fd);
        }
        become_user(pw, s, rundir);
        /* /etc/profile sets DISPLAY=:0.0 when unset: a Wayland session
         * must not see it, toolkits would try X first */
        char *cmd = g_find_program_in_path("dbus-run-session")
            ? g_strdup_printf("unset DISPLAY; exec dbus-run-session %s", s->exec)
            : g_strdup_printf("unset DISPLAY; exec %s", s->exec);
        execl("/bin/sh", "sh", "-l", "-c", cmd, NULL);
        _exit(127);
    }
    logmsg("wayland session %s for %s, pid %d", s->id, pw->pw_name, sess_pid);
    wait_session(FALSE);
    struct group *gr = getgrnam("tty");
    if (chown(tty, 0, gr ? gr->gr_gid : 0))
        logmsg("cannot chown %s back", tty);
    if (seatd > 0) {
        kill(seatd, SIGTERM);
        waitpid(seatd, NULL, 0);
    }
    g_free(tty);
    g_free(rundir);
}

static int daemon_main(gboolean background) {
    if (getuid() != 0) {
        fprintf(stderr, "cocon-dm: must run as root (try --test)\n");
        return 1;
    }
    if (background) {
        pid_t p = fork();
        if (p < 0)
            return 1;
        if (p > 0)
            return 0;
        setsid();
        int fd = open(LOG_FILE, O_WRONLY | O_CREAT | O_APPEND, 0640);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0)
            dup2(nul, 0);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
        }
    }
    FILE *pf = fopen(PID_FILE, "w");
    if (pf) {
        fprintf(pf, "%d\n", getpid());
        fclose(pf);
    }
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    signal(SIGPIPE, SIG_IGN);
    sessions_load();
    if (!sessions->len) {
        logmsg("no session in %s or %s", conf.xsessions, conf.wayland_sessions);
        return 1;
    }

    int fails = 0;
    while (fails < 5) {
        if (!start_x()) {
            fails++;
            sleep(2);
            continue;
        }
        char *user = NULL, *sid = NULL, *action = NULL;
        if (conf.autologin_user && !g_file_test(AUTOLOGGED, G_FILE_TEST_EXISTS)) {
            /* once per boot: /var/run is cleaned at boot */
            close(open(AUTOLOGGED, O_WRONLY | O_CREAT, 0600));
            user = g_strdup(conf.autologin_user);
            /* no session set: the last one used, like the greeter */
            sid = conf.autologin_session ? g_strdup(conf.autologin_session)
                                         : state_get("session");
            if (!sid)
                sid = g_strdup(conf.default_session);
            action = g_strdup("login");
        } else {
            action = run_greeter(&user, &sid);
        }
        if (!action) {
            logmsg("greeter ended without an answer");
            stop_x();
            fails++;
            sleep(1);
            continue;
        }
        fails = 0;
        if (strcmp(action, "login")) {
            stop_x();
            unlink(PID_FILE);
            execl("/bin/sh", "sh", "-c", !strcmp(action, "reboot")
                  ? conf.reboot : conf.poweroff, NULL);
            return 1;
        }
        struct passwd *pw = getpwnam(user);
        sessions_load();
        Session *s = session_find(sid);
        if (!s) {
            logmsg("unknown session %s, using the default", sid ? sid : "(none)");
            s = session_find(conf.default_session);
        }
        if (!s && sessions->len)
            s = sessions->pdata[0];
        if (!s) {
            logmsg("no session in %s or %s", conf.xsessions, conf.wayland_sessions);
            stop_x();
        } else if (pw) {
            state_save(user, s->id);
            if (s->wayland) {
                stop_x();
                run_wayland(pw, s);
            } else {
                run_x11(pw, s);
                stop_x();
            }
        } else {
            logmsg("unknown user %s", user);
            stop_x();
        }
        g_free(user);
        g_free(sid);
        g_free(action);
    }
    logmsg("too many failures, giving up");
    unlink(PID_FILE);
    return 1;
}

/* the daemon starts from rcS without LANG: take the system one */
static void system_lang(void) {
    char *c = NULL;
    if (getenv("LANG") || !g_file_get_contents("/etc/locale.conf", &c, NULL, NULL))
        return;
    char **lines = g_strsplit(c, "\n", -1);
    for (int i = 0; lines[i]; i++)
        if (g_str_has_prefix(lines[i], "LANG=")) {
            /* LANG="en_US.UTF-8": a shell file, quotes included */
            char *v = g_shell_unquote(g_strstrip(lines[i] + 5), NULL);
            if (v)
                setenv("LANG", v, 1);
            g_free(v);
        }
    g_strfreev(lines);
    g_free(c);
}

int main(int argc, char **argv) {
    const char *config = CONF_FILE;
    gboolean greeter = FALSE, test = FALSE, background = FALSE;
    int fd = -1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--greeter"))
            greeter = TRUE;
        else if (!strcmp(argv[i], "--test"))
            test = TRUE;
        else if (!strcmp(argv[i], "-d") || !strcmp(argv[i], "--daemon"))
            background = TRUE;
        else if (!strcmp(argv[i], "--fd") && i + 1 < argc)
            fd = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--config") && i + 1 < argc)
            config = argv[++i];
        else {
            printf("Usage: cocon-dm [-d] [--config FILE]\n"
                   "       cocon-dm --test\n");
            return strcmp(argv[i], "-h") && strcmp(argv[i], "--help");
        }
    }
    system_lang();
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    conf_load(config);
    if (greeter || test)
        return greeter_main(test ? -1 : fd);
    self_exe = g_file_read_link("/proc/self/exe", NULL);
    if (!self_exe)
        self_exe = g_strdup("/usr/bin/cocon-dm");
    return daemon_main(background);
}
