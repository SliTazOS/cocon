/* cocon-su — run a desktop command as root, GTK password dialog.
 *
 * - Backend doas first: admins (group wheel in /etc/doas.conf) give their
 *   own password at every launch (doas `persist` is keyed on the parent
 *   and the tty, new for each run), or none for `nopass` rules
 *   (cocon-ctrl-helper).
 * - doas says no (not an admin, no doas.conf) or is not installed:
 *   busybox `su -c`, root password, like tazbox su.
 * - Nothing is stored: the password goes from the entry to the backend's
 *   pty (doas and su read it from a tty) and is wiped. cocon-su is not
 *   setuid, doas/su do all the privileged work.
 * - The dialog only shows up when the backend prints its password prompt.
 * - The command output goes to stderr as it comes, LF line ends, and its
 *   exit status is ours: a GUI can run `cocon-su cmd` and read the log.
 *   SIGTERM/INT/HUP hang the command up (it is root, our kill cannot
 *   reach it) and exit 128+sig.
 *
 * Usage: cocon-su COMMAND [ARGS...]
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, busybox su, opendoas.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <pty.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/wait.h>

#define TRIES 3
#define LOG_MAX 4096            /* backend output kept to read its errors */

enum { BK_DOAS, BK_SU };
enum { R_DONE, R_AUTHFAIL, R_DENIED, R_CANCEL };

static gboolean g_gtk;
static int g_status;            /* exit status of the command (R_DONE) */
static volatile sig_atomic_t g_term;    /* SIGTERM/INT/HUP received */

/* A caller (a GUI Stop button) ends cocon-su: the command runs as root
 * and cannot get our signal, so run() closes the pty instead and the
 * kernel hangs it up (SIGHUP). No SA_RESTART: poll() wakes up. */
static void on_term(int sig) {
    g_term = sig;
}

#define ROOT_RUNDIR "/run/user/0"

static gboolean dbg(void) {
    return g_getenv("COCON_SU_DEBUG") != NULL;
}

/* glibc 2.20 has no explicit_bzero: volatile stores are not optimized out */
static void wipe(char *s) {
    volatile char *p = s;
    while (p && *p)
        *p++ = 0;
}

/* ---------- fullscreen password overlay ----------
 *
 * Same look as cocon-logout: an undecorated fullscreen dark window covers
 * the desktop, the keyboard is grabbed while it is up (no other client
 * gets the keys), Escape cancels, Enter validates. Built once, hidden
 * while the backend checks the password, shown again on a retry. */

static struct {
    GtkWidget *win, *entry, *err;
    int resp;                   /* GTK_RESPONSE_OK or CANCEL */
} ui;

static void ui_done(int resp) {
    ui.resp = resp;
    gtk_main_quit();
}

static gboolean ui_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w;
    (void)u;
    if (e->keyval == GDK_KEY_Escape) {
        ui_done(GTK_RESPONSE_CANCEL);
        return TRUE;
    }
    return FALSE;
}

static void ui_clicked(GtkButton *b, gpointer u) {
    (void)b;
    ui_done(GPOINTER_TO_INT(u));
}

static void ui_activate(GtkEntry *e, gpointer u) {
    (void)e;
    (void)u;
    ui_done(GTK_RESPONSE_OK);
}

/* Grab once mapped; the window manager may still be raising it */
static gboolean ui_grab(gpointer u) {
    (void)u;
    static int tries;
    GdkWindow *gw = gtk_widget_get_window(ui.win);
    GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
    if (gw && gdk_seat_grab(seat, gw, GDK_SEAT_CAPABILITY_KEYBOARD, TRUE,
            NULL, NULL, NULL, NULL) == GDK_GRAB_SUCCESS)
        return G_SOURCE_REMOVE;
    return ++tries < 20 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

/* Signal while the dialog is up: cancel it */
static gboolean ui_term(gpointer u) {
    (void)u;
    if (g_term)
        ui_done(GTK_RESPONSE_CANCEL);
    return G_SOURCE_CONTINUE;
}

static void ui_ungrab(void) {
    gdk_seat_ungrab(gdk_display_get_default_seat(gdk_display_get_default()));
}

static GtkWidget *ui_button(const char *label, int resp) {
    GtkWidget *b = gtk_button_new_with_mnemonic(label);
    gtk_widget_set_size_request(b, 150, 46);
    g_signal_connect(b, "clicked", G_CALLBACK(ui_clicked), GINT_TO_POINTER(resp));
    return b;
}

/* Live system: / is the initramfs (rootfs or tmpfs), as in cocon-welcome.
 * bootopts.sh gives the live user its own name as password (tux:tux) and
 * root has root: a live user does not know it, so the dialog says it. */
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

static void ui_build(int bk, char **cmd) {
    GtkCssProvider *css = gtk_css_provider_new();
    /* Without a compositor the alpha renders as solid black: fine. */
    gtk_css_provider_load_from_data(css,
        "#cocon-su { background-color: rgba(0,0,0,0.78); }"
        /* light text whatever the GTK theme, the overlay is always dark */
        "#cocon-su > box > label { color: #e6e8ed; }"
        "#cocon-su button { padding: 10px 18px; font-size: 13px; }"
        "#cocon-su entry { padding: 8px; font-size: 14px; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    ui.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(ui.win, "cocon-su");
    gtk_window_set_title(GTK_WINDOW(ui.win), _("Administrator rights"));
    gtk_window_set_icon_name(GTK_WINDOW(ui.win), "cocon-password");
    gtk_window_set_decorated(GTK_WINDOW(ui.win), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(ui.win), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(ui.win), TRUE);
    gtk_window_stick(GTK_WINDOW(ui.win));
    /* screen size too: fullscreen needs a window manager */
    GdkRectangle g;
    gdk_monitor_get_geometry(gdk_display_get_primary_monitor(gdk_display_get_default())
        ? gdk_display_get_primary_monitor(gdk_display_get_default())
        : gdk_display_get_monitor(gdk_display_get_default(), 0), &g);
    gtk_window_set_default_size(GTK_WINDOW(ui.win), g.width, g.height);
    gtk_window_fullscreen(GTK_WINDOW(ui.win));
    g_signal_connect(ui.win, "key-press-event", G_CALLBACK(ui_key), NULL);
    g_signal_connect(ui.win, "delete-event", G_CALLBACK(gtk_true), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(box, 420, -1);
    gtk_container_set_border_width(GTK_CONTAINER(box), 36);
    gtk_container_add(GTK_CONTAINER(ui.win), box);

    GtkWidget *img = gtk_image_new_from_icon_name("cocon-password", GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 64);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);

    /* What runs: the program name, the helper path is noise */
    char *prog = g_path_get_basename(cmd[0]);
    char *args = cmd[1] ? g_strjoinv(" ", cmd + 1) : g_strdup("");
    char *m = g_markup_printf_escaped("<span size=\"x-large\"><b>%s</b></span>\n\n"
        "%s <b>%s</b> %s", _("Administrator rights"),
        _("To run"), prog, args);
    GtkWidget *l = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(l), m);
    gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 46);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    g_free(m);
    g_free(args);
    g_free(prog);

    /* doas asks the admin's own password, su the root one: say which */
    if (bk == BK_DOAS)
        m = g_markup_printf_escaped(_("Type the password of <b>your account</b> (%s)."),
            g_get_user_name());
    else
        m = g_strdup(_("Type the password of the <b>root</b> account "
            "(system administrator), not yours."));
    if (is_live()) {
        char *live = bk == BK_DOAS
            ? g_markup_printf_escaped(_("Live system: the password is <b>%s</b>."),
                                      g_get_user_name())
            : g_markup_printf_escaped(_("Live system: the root password is <b>%s</b>."),
                                      "root");
        char *t = g_strconcat(m, "\n", live, NULL);
        g_free(m);
        g_free(live);
        m = t;
    }
    l = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(l), m);
    gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 46);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    g_free(m);

    ui.entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(ui.entry), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(ui.entry), GTK_INPUT_PURPOSE_PASSWORD);
    if (bk == BK_DOAS) {
        m = g_strdup_printf(_("Password of %s"), g_get_user_name());
        gtk_entry_set_placeholder_text(GTK_ENTRY(ui.entry), m);
        g_free(m);
    } else {
        gtk_entry_set_placeholder_text(GTK_ENTRY(ui.entry), _("Root password"));
    }
    g_signal_connect(ui.entry, "activate", G_CALLBACK(ui_activate), NULL);
    gtk_box_pack_start(GTK_BOX(box), ui.entry, FALSE, FALSE, 0);

    ui.err = gtk_label_new(NULL);
    gtk_box_pack_start(GTK_BOX(box), ui.err, FALSE, FALSE, 0);

    GtkWidget *bb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(bb, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(bb), ui_button(_("_Cancel"), GTK_RESPONSE_CANCEL),
        FALSE, FALSE, 0);
    GtkWidget *ok = ui_button(_("_OK"), GTK_RESPONSE_OK);
    gtk_style_context_add_class(gtk_widget_get_style_context(ok),
        GTK_STYLE_CLASS_SUGGESTED_ACTION);
    gtk_box_pack_start(GTK_BOX(bb), ok, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), bb, FALSE, FALSE, 6);
    gtk_widget_show_all(ui.win);
}

/* Password prompt. NULL on cancel; caller wipes and frees. The backend
 * cannot change between tries of one run (su fallback comes before any
 * prompt), so the window built for the first prompt is reused. */
static char *ask(int bk, char **cmd, const char *err) {
    if (!g_gtk && !(g_gtk = gtk_init_check(NULL, NULL))) {
        g_printerr("cocon-su: cannot open display\n");
        return NULL;
    }
    static int built_bk = -1;
    if (ui.win && built_bk != bk) {
        gtk_widget_destroy(ui.win);
        ui.win = NULL;
    }
    if (!ui.win)
        ui_build(bk, cmd);
    built_bk = bk;
    if (err) {
        char *m = g_markup_printf_escaped("<span foreground=\"#ef5b43\"><b>%s</b></span>", err);
        gtk_label_set_markup(GTK_LABEL(ui.err), m);
        g_free(m);
    }
    gtk_widget_show(ui.win);
    gtk_window_present(GTK_WINDOW(ui.win));
    gtk_widget_grab_focus(ui.entry);
    g_timeout_add(50, ui_grab, NULL);
    ui.resp = GTK_RESPONSE_CANCEL;
    guint watch = g_timeout_add(100, ui_term, NULL);
    gtk_main();
    g_source_remove(watch);

    char *pw = NULL;
    if (ui.resp == GTK_RESPONSE_OK)
        pw = g_strdup(gtk_entry_get_text(GTK_ENTRY(ui.entry)));
    /* GtkEntryBuffer zeroes the text it drops */
    gtk_entry_set_text(GTK_ENTRY(ui.entry), "");
    ui_ungrab();
    gtk_widget_hide(ui.win);
    while (gtk_events_pending())
        gtk_main_iteration();
    return pw;
}

/* Backend argv: doas -- CMD..., or su -c 'quoted CMD' (busybox su keeps
 * DISPLAY/XAUTHORITY without -l). */
static char **backend_argv(int bk, char **cmd) {
    GPtrArray *a = g_ptr_array_new();
    /* Under Wayland the XDG_RUNTIME_DIR of root (see run()) must exist:
     * libwayland keeps its shm files there and GTK crashes without them.
     * Made once per boot, other runs keep the plain command (doas nopass
     * rules match it). */
    gboolean mk = g_getenv("WAYLAND_DISPLAY") &&
        !g_file_test(ROOT_RUNDIR, G_FILE_TEST_IS_DIR);
    if (bk == BK_DOAS) {
        g_ptr_array_add(a, g_strdup("doas"));
        g_ptr_array_add(a, g_strdup("--"));
        if (mk) {
            g_ptr_array_add(a, g_strdup("/bin/sh"));
            g_ptr_array_add(a, g_strdup("-c"));
            g_ptr_array_add(a, g_strdup("mkdir -p -m 0700 " ROOT_RUNDIR
                                        "; exec \"$@\""));
            g_ptr_array_add(a, g_strdup("sh"));
        }
        for (int i = 0; cmd[i]; i++)
            g_ptr_array_add(a, g_strdup(cmd[i]));
    } else {
        GString *s = g_string_new(mk ? "mkdir -p -m 0700 " ROOT_RUNDIR
                                       "; exec " : "");
        for (int i = 0; cmd[i]; i++) {
            char *q = g_shell_quote(cmd[i]);
            g_string_append_printf(s, "%s%s", i ? " " : "", q);
            g_free(q);
        }
        g_ptr_array_add(a, g_strdup("su"));
        g_ptr_array_add(a, g_strdup("-c"));
        g_ptr_array_add(a, g_string_free(s, FALSE));
    }
    g_ptr_array_add(a, NULL);
    return (char **)g_ptr_array_free(a, FALSE);
}

/* Prompt at the end of what the backend printed since its last newline:
 * "doas (tux@slitaz) password: " or busybox "Password: ". */
static gboolean is_prompt(const char *tail) {
    const char *p = strstr(tail, "assword");
    if (!p)
        return FALSE;
    size_t n = strlen(p);
    while (n && p[n - 1] == ' ')
        n--;
    return n && p[n - 1] == ':';
}

/* Forward command output to stderr, live, with the pty's CRLF line ends
 * (onlcr) back to LF: a reader splits lines on \n. */
static void out(const char *b, size_t n) {
    static gboolean cr;
    for (size_t i = 0; i < n; i++) {
        if (cr && b[i] != '\n')
            fputc('\r', stderr);
        cr = b[i] == '\r';
        if (!cr)
            fputc(b[i], stderr);
    }
    fflush(stderr);
}

/* One backend run in a pty: answer its prompt with the dialog, forward
 * the command output to stderr as it comes, wait for it. Output before
 * any prompt (doas nopass) streams from its first full line, unless it
 * is the "doas: ..." refusal that sends us to su. */
static int run(int bk, char **cmd, const char *err) {
    char **argv = backend_argv(bk, cmd);
    /* root gets its own XDG_RUNTIME_DIR below: give it the absolute
     * socket path (built before the fork, no malloc in the child) */
    const char *wl = g_getenv("WAYLAND_DISPLAY");
    const char *rt = g_getenv("XDG_RUNTIME_DIR");
    char *wl_abs = wl && *wl && *wl != '/' && rt && *rt ?
        g_build_filename(rt, wl, NULL) : NULL;
    int fd;
    pid_t pid = forkpty(&fd, NULL, NULL, NULL);
    if (pid < 0) {
        g_printerr("cocon-su: forkpty: %s\n", g_strerror(errno));
        g_strfreev(argv);
        g_free(wl_abs);
        g_status = 1;
        return R_DONE;
    }
    if (pid == 0) {
        /* busybox su keeps the user's XDG dirs: root would write its
         * config, data and cache in the user's home, owned by root */
        unsetenv("XDG_CONFIG_HOME");
        unsetenv("XDG_DATA_HOME");
        unsetenv("XDG_CACHE_HOME");
        /* GTK refuses Wayland without a runtime dir: point root to its
         * own, never the user's (backend_argv() makes it under Wayland) */
        setenv("XDG_RUNTIME_DIR", ROOT_RUNDIR, 1);
        if (wl_abs)
            setenv("WAYLAND_DISPLAY", wl_abs, 1);
        execvp(argv[0], argv);
        _exit(127);
    }
    if (dbg())
        g_printerr("cocon-su: backend %s, pid %d\n", argv[0], pid);
    g_strfreev(argv);
    g_free(wl_abs);

    GString *log = g_string_new(NULL);   /* first LOG_MAX bytes */
    GString *tail = g_string_new(NULL);  /* since the last newline */
    GString *pre = g_string_new(NULL);   /* held until we know what it is */
    gboolean asked = FALSE, exited = FALSE, streamed = FALSE;
    int st = 0, res = R_DONE;
    char buf[1024];
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        int r = poll(&p, 1, 500);
        if (g_term) {
            close(fd);          /* hang the command up */
            fd = -1;
            break;
        }
        if (r < 0 && errno != EINTR)
            break;
        if (r > 0) {
            ssize_t n = read(fd, buf, sizeof buf);
            if (n <= 0)         /* EIO: the pty slave side is closed */
                break;
            if (log->len < LOG_MAX)
                g_string_append_len(log, buf, MIN((gsize)n, LOG_MAX - log->len));
            if (asked || streamed) {
                out(buf, n);
            } else {
                g_string_append_len(pre, buf, n);
                if (memchr(buf, '\n', n) && !(bk == BK_DOAS
                        && g_str_has_prefix(pre->str, "doas: "))) {
                    streamed = TRUE;
                    out(pre->str, pre->len);
                    g_string_truncate(pre, 0);
                }
            }
            for (ssize_t i = 0; i < n; i++) {
                if (buf[i] == '\n' || buf[i] == '\r')
                    g_string_truncate(tail, 0);
                else if (tail->len < 256)
                    g_string_append_c(tail, buf[i]);
            }
            if (!asked && is_prompt(tail->str)) {
                asked = TRUE;
                g_string_truncate(tail, 0);
                g_string_truncate(pre, 0);      /* the prompt itself */
                char *pw = ask(bk, cmd, err);
                if (!pw) {
                    kill(pid, SIGTERM);
                    res = R_CANCEL;
                    break;
                }
                if (write(fd, pw, strlen(pw)) < 0 || write(fd, "\n", 1) < 0)
                    g_printerr("cocon-su: write: %s\n", g_strerror(errno));
                wipe(pw);
                g_free(pw);
            }
            continue;
        }
        /* GUI apps may leave children holding the pty: check our own */
        if (waitpid(pid, &st, WNOHANG) == pid) {
            exited = TRUE;
            break;
        }
    }
    if (fd >= 0)
        close(fd);
    if (!exited && !g_term)
        waitpid(pid, &st, 0);
    /* Hung up: give the command 5 s to go, it may ignore SIGHUP */
    for (int i = 0; !exited && g_term && i < 50; i++) {
        if (waitpid(pid, &st, WNOHANG) == pid)
            exited = TRUE;
        else
            g_usleep(100000);
    }
    if (dbg())
        g_printerr("cocon-su: backend output:\n%s\n", log->str);

    if (res == R_DONE) {
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
        g_status = code;
        /* doas: errx() exit 1, busybox su: exit 1 */
        if (code == 1 && asked && (strstr(log->str, "Authentication failed")
                || strstr(log->str, "incorrect password")))
            res = R_AUTHFAIL;
        else if (code == 1 && !asked && !streamed && bk == BK_DOAS
                && strstr(log->str, "doas: "))
            res = R_DENIED;     /* not permitted, no or bad doas.conf */
        else if (!asked && !streamed)
            out(pre->str, pre->len);
    }
    g_string_free(log, TRUE);
    g_string_free(tail, TRUE);
    g_string_free(pre, TRUE);
    return res;
}

static gboolean system_theme(const char *name) {
    char *d = g_build_filename("/usr/share/themes", name, "gtk-3.0", NULL);
    gboolean ok = g_file_test(d, G_FILE_TEST_IS_DIR);
    g_free(d);
    return ok;
}

/* The session announces the user's theme to every client (XSETTINGS),
 * root apps included. An accent copy, ~/.themes/<theme>-<rrggbb>, is out
 * of root's reach and GTK would fall back to its light default: give
 * root the system theme it was made from, dark or light alike. */
static void root_theme(void) {
    if (g_getenv("GTK_THEME"))
        return;
    if (!g_gtk && !(g_gtk = gtk_init_check(NULL, NULL)))
        return;
    char *name = NULL;
    g_object_get(gtk_settings_get_default(), "gtk-theme-name", &name, NULL);
    size_t n = name ? strlen(name) : 0;
    if (n > 7 && name[n - 7] == '-' && !system_theme(name)) {
        gboolean hex = TRUE;
        for (size_t i = n - 6; i < n; i++)
            hex = hex && g_ascii_isxdigit(name[i]);
        name[n - 7] = '\0';
        if (hex && system_theme(name)) {
            g_setenv("GTK_THEME", name, TRUE);
            if (dbg())
                g_printerr("cocon-su: GTK_THEME=%s for root\n", name);
        }
    }
    g_free(name);
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    g_setenv("NO_AT_BRIDGE", "1", TRUE);

    if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        g_printerr("Usage: cocon-su COMMAND [ARGS...]\n");
        return argc < 2 ? 1 : 0;
    }
    char **cmd = argv + 1;
    /* One quoted argument ("tazbox locale" from a `tazbox su "..."` Exec
     * line) is split into words, as tazbox su does. */
    char **split = NULL;
    if (argc == 2 && strchr(cmd[0], ' ')
            && g_shell_parse_argv(cmd[0], NULL, &split, NULL))
        cmd = split;
    if (getuid() == 0) {
        execvp(cmd[0], cmd);
        g_printerr("cocon-su: %s: %s\n", cmd[0], g_strerror(errno));
        return 127;
    }

    struct sigaction sa = { 0 };
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    root_theme();

    char *doas = g_find_program_in_path("doas");
    int bk = doas ? BK_DOAS : BK_SU;
    g_free(doas);
    const char *err = NULL;
    for (int i = 0; i < TRIES; i++) {
        int r = run(bk, cmd, err);
        if (g_term)
            return 128 + g_term;
        if (r == R_DENIED && bk == BK_DOAS) {
            if (dbg())
                g_printerr("cocon-su: doas refused, trying su\n");
            bk = BK_SU;
            i--;                /* not a password try */
            continue;
        }
        if (r == R_CANCEL)
            return 1;
        if (r == R_DONE)
            return g_status;
        err = _("Wrong password, try again.");
    }
    return 1;
}
