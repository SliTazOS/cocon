/* cocon-logout — SliTaz session logout dialog (GTK3).
 *
 * Single central logout tool for the SliTaz LXDE/Openbox desktop.
 * Replaces `tazbox logout` (yad/GTK2, slitaz-tools) and `lxde-logout`
 * / `lxsession-logout` (unmaintained, ConsoleKit/HAL backends dead on
 * SliTaz so only the Logout button ever shows).
 *
 * Usage:
 *   cocon-logout                 show the action dialog
 *   cocon-logout lock            lock the screen (cocon-lock), no confirm
 *   cocon-logout suspend         suspend (locked first, see lock.conf)
 *   cocon-logout exit|reboot|halt [--force]
 *                                run one action; a 5 s auto-confirm dialog
 *                                shows first unless --force is given
 *                                (cocon-ctrl session buttons use --force).
 *   Aliases: shutdown|poweroff = halt, logout = exit.
 *
 * Backend parity with the old `tazbox logout`:
 *   exit   -> Cocon: kill $COCON_SESSION_PID (cocon-session ends the WM);
 *             LXDE: kill $_LXSESSION_PID + `openbox --exit`;
 *             openbox: `openbox --exit`; compiz: killall; else jwm/openbox.
 *   reboot -> `reboot || reboot -f`
 *   halt   -> `poweroff || poweroff -f`
 *
 * Build: see src/Makefile. Runtime deps: gtk+3 only (already on SliTaz LXDE).
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-logout"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define CONFIRM_TIMEOUT 5

typedef enum { ACT_NONE, ACT_EXIT, ACT_REBOOT, ACT_HALT, ACT_LOCK,
               ACT_SUSPEND } Action;

/* Root half of cocon-ctrl: its suspend action runs through doas with no
 * password for admins (group wheel, /etc/doas.conf). */
#define CTRL_HELPER "/usr/libexec/cocon-ctrl-helper"

static gboolean opt_force = FALSE;
static gboolean opt_dryrun = FALSE; /* test mode: dialogs run, no action executed */

static gboolean dbg(void) {
    return getenv("COCON_LOGOUT_DEBUG") != NULL;
}

/* ---------- backends (same commands as tazbox logout) ---------- */

static void do_exit(void) {
    const char *desk = g_getenv("XDG_CURRENT_DESKTOP");
    const char *lxpid = g_getenv("_LXSESSION_PID");
    const char *dsess = g_getenv("DESKTOP_SESSION");
    const char *cpid = g_getenv("COCON_SESSION_PID");
    if (dbg())
        g_printerr("cocon-logout: exit (XDG_CURRENT_DESKTOP=%s)\n",
                   desk ? desk : "(unset)");
    /* cocon-session: SIGTERM ends its children, the WM included */
    if (cpid && atoi(cpid) > 1) {
        char *path = g_strdup_printf("/proc/%d/comm", atoi(cpid));
        char *comm = NULL;
        gboolean ours = g_file_get_contents(path, &comm, NULL, NULL)
            && g_str_has_prefix(comm, "cocon-session\n");
        g_free(path);
        g_free(comm);
        if (ours && kill((pid_t)atoi(cpid), SIGTERM) == 0)
            _exit(0);
    }
    if (desk && (strcmp(desk, "LXDE") == 0 || strcmp(desk, "Cocon") == 0)) {
        if (lxpid && lxpid[0])
            kill((pid_t)atoi(lxpid), SIGTERM);
        if (dsess && strcmp(dsess, "compiz") == 0)
            system("killall compiz 2>/dev/null");
        execlp("openbox", "openbox", "--exit", NULL);
    } else if (desk && strcmp(desk, "openbox") == 0) {
        execlp("openbox", "openbox", "--exit", NULL);
    } else if (desk && strcmp(desk, "compiz") == 0) {
        system("killall compiz 2>/dev/null");
    } else {
        /* WM without XDG var: try jwm, then openbox, then lxsession pid. */
        if (system("jwm -exit 2>/dev/null") != 0)
            execlp("openbox", "openbox", "--exit", NULL);
        if (lxpid && lxpid[0])
            kill((pid_t)atoi(lxpid), SIGTERM);
    }
    _exit(0);
}

static void do_reboot(void) {
    if (dbg())
        g_printerr("cocon-logout: reboot\n");
    if (system("reboot 2>/dev/null") != 0)
        system("reboot -f 2>/dev/null");
}

static void do_halt(void) {
    if (dbg())
        g_printerr("cocon-logout: halt\n");
    if (system("poweroff 2>/dev/null") != 0)
        system("poweroff -f 2>/dev/null");
}

/* Lock: the session and its windows stay. cocon-lock is optional, the
 * button only shows when it is installed. Our overlay is gone by now:
 * sync so the X server has unmapped it before cocon-lock grabs. */
static void do_lock(void) {
    if (dbg())
        g_printerr("cocon-logout: lock\n");
    gdk_display_sync(gdk_display_get_default());
    execlp("cocon-lock", "cocon-lock", NULL);
    g_printerr("cocon-logout: cannot run cocon-lock\n");
}

static gboolean have_lock(void) {
    gchar *p = g_find_program_in_path("cocon-lock");
    gboolean ok = p != NULL;
    g_free(p);
    return ok;
}

/* "doas -n HELPER ARG" (or the helper alone for root): never prompts,
 * so no password dialog can hide under a locked screen. */
static void helper_argv(const char **argv, const char *arg) {
    int i = 0;
    if (getuid() != 0) {
        argv[i++] = "doas";
        argv[i++] = "-n";
    }
    argv[i++] = CTRL_HELPER;
    argv[i++] = arg;
    argv[i] = NULL;
}

/* Suspend shows only when the helper may run without a password and the
 * kernel can suspend to RAM. */
static gboolean have_suspend(void) {
    if (!g_file_test(CTRL_HELPER, G_FILE_TEST_IS_EXECUTABLE))
        return FALSE;
    const char *argv[6];
    helper_argv(argv, "can-suspend");
    int st = 1;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                      G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL,
                      &st, NULL))
        return FALSE;
    return g_spawn_check_exit_status(st, NULL);
}

/* lock.conf [lock] suspend, the cocon-prefs switch (default on) */
static gboolean lock_before_suspend(void) {
    gboolean on = TRUE;
    char *user = g_build_filename(g_get_user_config_dir(), "cocon",
                                  "lock.conf", NULL);
    const char *files[] = { user, "/etc/xdg/cocon/lock.conf" };
    for (int i = 0; i < 2; i++) {
        GKeyFile *kf = g_key_file_new();
        if (g_key_file_load_from_file(kf, files[i], G_KEY_FILE_NONE, NULL)) {
            GError *e = NULL;
            gboolean v = g_key_file_get_boolean(kf, "lock", "suspend", &e);
            if (!e)
                on = v;
            g_clear_error(&e);
            g_key_file_free(kf);
            break;
        }
        g_key_file_free(kf);
    }
    g_free(user);
    return on;
}

/* cocon-lock COMMAND runs the command once the screen is locked: on
 * resume the lock is already there. */
static void do_suspend(void) {
    const char *argv[8];
    int i = 0;
    gboolean lock = have_lock() && lock_before_suspend();
    if (lock)
        argv[i++] = "cocon-lock";
    helper_argv(argv + i, "suspend");
    if (dbg())
        g_printerr("cocon-logout: suspend%s\n", lock ? " (locked)" : "");
    gdk_display_sync(gdk_display_get_default());
    execvp(argv[0], (char **)argv);
    g_printerr("cocon-logout: cannot run %s\n", argv[0]);
}

static void run_action(Action a) {
    const char *name =
        a == ACT_EXIT ? "exit" : a == ACT_REBOOT ? "reboot" :
        a == ACT_LOCK ? "lock" : a == ACT_SUSPEND ? "suspend" : "halt";
    if (opt_dryrun) {
        /* NEVER execute in test mode: the live desktop shares our env
         * (COCON_SESSION_PID would end the real session). */
        g_printerr("cocon-logout: DRY-RUN %s (not executed)\n", name);
        return;
    }
    switch (a) {
    case ACT_EXIT:   do_exit();   break;
    case ACT_REBOOT: do_reboot(); break;
    case ACT_HALT:   do_halt();   break;
    case ACT_LOCK:   do_lock();   break;
    case ACT_SUSPEND: do_suspend(); break;
    default: break;
    }
}

static Action parse_action(const char *s) {
    if (!s)
        return ACT_NONE;
    if (strcmp(s, "exit") == 0 || strcmp(s, "logout") == 0 || strcmp(s, "4") == 0)
        return ACT_EXIT;
    if (strcmp(s, "reboot") == 0 || strcmp(s, "3") == 0)
        return ACT_REBOOT;
    if (strcmp(s, "halt") == 0 || strcmp(s, "shutdown") == 0 ||
        strcmp(s, "poweroff") == 0 || strcmp(s, "2") == 0)
        return ACT_HALT;
    if (strcmp(s, "lock") == 0)
        return ACT_LOCK;
    if (strcmp(s, "suspend") == 0)
        return ACT_SUSPEND;
    return ACT_NONE;
}

/* ---------- fullscreen overlay (freezes the desktop, like lxsession-logout) ----------
 *
 * Both dialogs run on an undecorated fullscreen window with a dark
 * background: every pixel is covered, clicks can no longer reach the
 * windows below, and Escape cancels. Same NORMAL + undecorated +
 * keep_above + stick pattern as cocon-dash/ctrl/dock. */

typedef struct {
    GtkWidget *win;
    int response; /* 0 = cancel/dismissed, else action id (4/3/2) or 1 = OK */
} Overlay;

static gboolean overlay_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w;
    Overlay *o = u;
    if (e->keyval == GDK_KEY_Escape) {
        o->response = 0;
        gtk_main_quit();
        return TRUE;
    }
    return FALSE;
}

static void overlay_done(GtkButton *b, gpointer u) {
    (void)b;
    Overlay *o = u;
    o->response = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "resp"));
    gtk_main_quit();
}

/* Fullscreen dark window + centered content box. Caller packs widgets
 * into `content`, runs gtk_main(), reads o.response. */
static GtkWidget *overlay_begin(Overlay *o, const char *icon) {
    static gboolean css_done = FALSE;
    if (!css_done) {
        GtkCssProvider *css = gtk_css_provider_new();
        /* Without a compositor the alpha renders as solid black: fine. */
        gtk_css_provider_load_from_data(css,
            "#cocon-logout { background-color: rgba(0,0,0,0.78); }"
            "#cocon-logout button { padding: 10px 18px; font-size: 13px; }",
            -1, NULL);
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        css_done = TRUE;
    }
    o->response = 0;
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    o->win = win;
    gtk_widget_set_name(win, "cocon-logout");
    gtk_window_set_title(GTK_WINDOW(win), _("SliTaz Logout"));
    gtk_window_set_icon_name(GTK_WINDOW(win), icon);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_fullscreen(GTK_WINDOW(win));
    gtk_window_stick(GTK_WINDOW(win));
    g_signal_connect(win, "key-press-event", G_CALLBACK(overlay_key), o);

    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_halign(content, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(content, GTK_ALIGN_CENTER);
    /* Taller box: generous padding around a ~340px column. */
    gtk_widget_set_size_request(content, 340, -1);
    gtk_container_set_border_width(GTK_CONTAINER(content), 36);
    gtk_container_add(GTK_CONTAINER(win), content);
    return content;
}

static GtkWidget *action_button(const char *label, const char *icon, int resp,
        Overlay *o) {
    GtkWidget *b = gtk_button_new_with_label(label);
    if (icon) {
        GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
        gtk_button_set_image(GTK_BUTTON(b), img);
        gtk_button_set_image_position(GTK_BUTTON(b), GTK_POS_LEFT);
    }
    gtk_widget_set_size_request(b, 300, 52);
    g_object_set_data(G_OBJECT(b), "resp", GINT_TO_POINTER(resp));
    g_signal_connect(b, "clicked", G_CALLBACK(overlay_done), o);
    return b;
}

static void overlay_end(Overlay *o) {
    gtk_widget_show_all(o->win);
    gtk_window_present(GTK_WINDOW(o->win));
    gtk_main();
    gtk_widget_destroy(o->win);
}

/* ---------- confirm dialog (5 s auto-execute, like tazbox) ---------- */

typedef struct {
    Overlay *o;
    GtkWidget *label;
    int remaining;
    Action action;
} ConfirmCtx;

/* Big dialog image: the cocon-icons tile (the buttons keep the theme). */
static const char *action_icon(Action a) {
    return a == ACT_EXIT ? "cocon-logout" :
           a == ACT_REBOOT ? "cocon-reboot" : "cocon-shutdown";
}

static const char *action_doing(Action a) {
    return a == ACT_EXIT ? _("Closing the X session...") :
           a == ACT_REBOOT ? _("Rebooting the system...") :
           _("Shutting down the system...");
}

static void confirm_set_text(ConfirmCtx *c) {
    gchar *t = g_strdup_printf(
        _("%s\n\nSelected action will be executed automatically in %d seconds."),
        action_doing(c->action), c->remaining);
    gtk_label_set_markup(GTK_LABEL(c->label), t);
    g_free(t);
}

static gboolean confirm_tick(gpointer u) {
    ConfirmCtx *c = u;
    c->remaining--;
    if (c->remaining <= 0) {
        c->o->response = 1;
        gtk_main_quit();
        return G_SOURCE_REMOVE;
    }
    confirm_set_text(c);
    return G_SOURCE_CONTINUE;
}

/* Returns TRUE when the action must run. */
static gboolean confirm_dialog(Action a) {
    Overlay o;
    GtkWidget *box = overlay_begin(&o, action_icon(a));
    GtkWidget *img = gtk_image_new_from_icon_name(
        action_icon(a), GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 64);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 6);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 6);

    ConfirmCtx ctx = { &o, label, CONFIRM_TIMEOUT, a };
    confirm_set_text(&ctx);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 10);
    GtkWidget *cancel = action_button(_("Cancel"), NULL, 0, &o);
    gtk_widget_set_size_request(cancel, 140, 44);
    GtkWidget *ok = action_button(_("OK"), NULL, 1, &o);
    gtk_widget_set_size_request(ok, 140, 44);
    gtk_box_pack_start(GTK_BOX(row), cancel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), ok, FALSE, FALSE, 0);

    g_timeout_add_seconds(1, confirm_tick, &ctx);
    overlay_end(&o);
    return o.response == 1;
}

/* ---------- main action dialog ---------- */

static Action choice_dialog(void) {
    Overlay o;
    GtkWidget *box = overlay_begin(&o, "cocon-logout");
    GtkWidget *img = gtk_image_new_from_icon_name(
        "cocon-logout", GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 64);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 6);
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
    gtk_label_set_markup(GTK_LABEL(label),
        g_strdup_printf("<b><big>%s</big></b>",
            _("SliTaz Logout - Please choose an action:")));
    gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 10);

    /* Response ids mirror the old yad --button exit codes (4/3/2). */
    if (have_lock())
        gtk_box_pack_start(GTK_BOX(box),
            action_button(_("Lock screen"), "system-lock-screen", 5, &o),
            FALSE, FALSE, 0);
    if (have_suspend())
        gtk_box_pack_start(GTK_BOX(box),
            action_button(_("Suspend"), "system-suspend", 6, &o),
            FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        action_button(_("Close X session"), "system-log-out", 4, &o),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        action_button(_("Reboot system"), "system-reboot", 3, &o),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        action_button(_("Shutdown system"), "system-shutdown", 2, &o),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        action_button(_("Cancel"), NULL, 0, &o),
        FALSE, FALSE, 0);

    overlay_end(&o);
    switch (o.response) {
    case 6: return ACT_SUSPEND;
    case 5: return ACT_LOCK;
    case 4: return ACT_EXIT;
    case 3: return ACT_REBOOT;
    case 2: return ACT_HALT;
    default: return ACT_NONE;
    }
}

static void usage(void) {
    g_printerr("%s\n",
        _("Usage: cocon-logout [lock|suspend|exit|reboot|halt] [--force] [--dry-run]\n"
          "  no argument shows the logout dialog.\n"
          "  lock locks the screen at once (cocon-lock).\n"
          "  suspend suspends, locked first unless cocon-prefs says not to.\n"
          "  --force skips the 5 s confirmation (used by cocon-ctrl).\n"
          "  --dry-run runs the dialogs but never executes the action (tests)."));
}

int main(int argc, char *argv[]) {
    g_setenv("NO_AT_BRIDGE", "1", TRUE); /* no a11y bus on SliTaz, avoids warning */
    /* The live session exports e.g. fr_CH.UTF-8 but this box only ships
     * C/POSIX/en_US.utf8: a failed setlocale makes GTK print
     * "Locale not supported by C library" on every start. Fall back to
     * plain C silently instead of leaving a bogus LANG behind. */
    if (!setlocale(LC_ALL, "")) {
        unsetenv("LANG");
        unsetenv("LC_ALL");
        unsetenv("LANGUAGE");
        setlocale(LC_ALL, "C");
    }
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    gtk_init(&argc, &argv);

    Action a = ACT_NONE;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--force") == 0 || strcmp(argv[i], "-f") == 0)
            opt_force = TRUE;
        else if (strcmp(argv[i], "--dry-run") == 0)
            opt_dryrun = TRUE;
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage();
            return 0;
        } else if (argv[i][0] == '-') {
            usage();
            return 1;
        } else {
            a = parse_action(argv[i]);
            if (a == ACT_NONE) {
                usage();
                return 1;
            }
        }
    }

    if (a == ACT_NONE)
        a = choice_dialog();
    if (a == ACT_NONE)
        return 0; /* cancelled */
    /* nothing is lost on a lock or a suspend: no confirmation */
    if (a != ACT_LOCK && a != ACT_SUSPEND && !opt_force && !confirm_dialog(a))
        return 0; /* cancelled at confirm step */
    run_action(a);
    return 0;
}
