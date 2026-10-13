/* lxtaz-welcome — SliTaz first-login welcome window (GTK3).
 *
 * One window with a few big buttons pointing new users at the right
 * tools: packages, settings, installer, terminal, bug report. No doc
 * inside: help lives on the web (forum, wiki, release notes).
 *
 * Usage:
 *   lxtaz-welcome              show the window
 *   lxtaz-welcome --autostart  same, unless "Show at startup" was unticked
 *                              (XDG autostart entry uses this)
 *
 * A button only shows when its program is installed, "Install SliTaz"
 * only on a live system. Web links are clickable only when a browser
 * handles https, plain selectable text otherwise (core has no browser).
 * Startup choice: ~/.config/lxtaz/welcome-hide exists = do not autostart.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3 only.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "lxtaz-welcome"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

typedef struct {
    const char *label;
    const char *desc;
    const char *icon;
    const char *cmd;   /* command line run on click */
    const char *bin;   /* program that must be in PATH for the button to show */
    gboolean live_only;
} Entry;

static const Entry entries[] = {
    { N_("Install software"),
      N_("Browse and add thousands of packages"),
      "system-software-install", "tazbox su spk-gui", "spk-gui", FALSE },
    { N_("Settings"),
      N_("Network, users, language, hardware... Quick settings: Ctrl+Super"),
      "preferences-system", "tazbox su trame-gui", "trame-gui", FALSE },
    { N_("Install SliTaz"),
      N_("Copy this live system to a disk or a USB key"),
      "drive-harddisk", "subox tazinst-gtk", "tazinst-gtk", TRUE },
    { N_("Terminal"),
      N_("The command line, sudo for admin tasks"),
      "utilities-terminal", "sakura", "sakura", FALSE },
    { N_("Report a problem"),
      N_("Something broken? Tell us in two clicks"),
      "filature-report", "filature-report-gtk", "filature-report-gtk", FALSE },
};

static gboolean dbg(void) {
    return getenv("LXTAZ_WELCOME_DEBUG") != NULL;
}

static char *hide_file(void) {
    return g_build_filename(g_get_user_config_dir(), "lxtaz", "welcome-hide", NULL);
}

/* Release string from /etc/slitaz-release ("5.1", "cooking"...). */
static char *slitaz_release(void) {
    char *rel = NULL;
    if (g_file_get_contents("/etc/slitaz-release", &rel, NULL, NULL))
        g_strstrip(rel);
    if (!rel || !rel[0]) {
        g_free(rel);
        rel = g_strdup("cooking");
    }
    return rel;
}

/* Live system: / is the initramfs (rootfs or tmpfs), as in tazhelper. */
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

static gboolean have_browser(void) {
    GAppInfo *app = g_app_info_get_default_for_uri_scheme("https");
    if (!app)
        return FALSE;
    g_object_unref(app);
    return TRUE;
}

static void on_entry_clicked(GtkButton *b, gpointer u) {
    (void)b;
    const Entry *e = u;
    GError *err = NULL;
    if (dbg())
        g_printerr("lxtaz-welcome: run '%s'\n", e->cmd);
    if (!g_spawn_command_line_async(e->cmd, &err)) {
        g_printerr("lxtaz-welcome: %s\n", err->message);
        g_error_free(err);
    }
}

static void on_startup_toggled(GtkToggleButton *t, gpointer u) {
    (void)u;
    char *f = hide_file();
    if (gtk_toggle_button_get_active(t)) {
        g_unlink(f);
    } else {
        char *dir = g_path_get_dirname(f);
        g_mkdir_with_parents(dir, 0755);
        g_file_set_contents(f, "", 0, NULL);
        g_free(dir);
    }
    g_free(f);
}

/* Big button: icon on the left, bold label over a smaller description. */
static GtkWidget *entry_button(const Entry *e) {
    GtkWidget *b = gtk_button_new();
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    GtkWidget *img = gtk_image_new_from_icon_name(e->icon, GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 32);
    gtk_box_pack_start(GTK_BOX(row), img, FALSE, FALSE, 0);

    GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *title = gtk_label_new(NULL);
    char *m = g_markup_printf_escaped("<b>%s</b>", _(e->label));
    gtk_label_set_markup(GTK_LABEL(title), m);
    g_free(m);
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    GtkWidget *desc = gtk_label_new(_(e->desc));
    gtk_widget_set_halign(desc, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(desc), TRUE);
    gtk_label_set_xalign(GTK_LABEL(desc), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(desc), "dim-label");
    gtk_box_pack_start(GTK_BOX(text), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(text), desc, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), text, TRUE, TRUE, 0);

    gtk_container_add(GTK_CONTAINER(b), row);
    g_signal_connect(b, "clicked", G_CALLBACK(on_entry_clicked), (gpointer)e);
    return b;
}

/* One help line: "Name: url", a link when a browser exists. */
static GtkWidget *help_link(const char *name, const char *url, gboolean browser) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *l = gtk_label_new(name);
    gtk_box_pack_start(GTK_BOX(row), l, FALSE, FALSE, 0);
    GtkWidget *u;
    if (browser) {
        u = gtk_link_button_new(url);
        gtk_button_set_relief(GTK_BUTTON(u), GTK_RELIEF_NONE);
    } else {
        u = gtk_label_new(url);
        gtk_label_set_selectable(GTK_LABEL(u), TRUE);
    }
    gtk_box_pack_start(GTK_BOX(row), u, FALSE, FALSE, 0);
    return row;
}

static void build_window(void) {
    char *rel = slitaz_release();
    gboolean live = is_live();
    gboolean browser = have_browser();
    if (dbg())
        g_printerr("lxtaz-welcome: release=%s live=%d browser=%d\n",
                   rel, live, browser);

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(win, "lxtaz-welcome");
    gtk_window_set_title(GTK_WINDOW(win), _("Welcome to SliTaz"));
    gtk_window_set_icon_name(GTK_WINDOW(win), "lxtaz-welcome");
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_window_set_default_size(GTK_WINDOW(win), 480, -1);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 20);
    gtk_container_add(GTK_CONTAINER(win), box);

    /* Header: icon, title with the release, tagline. */
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    GtkWidget *logo = gtk_image_new_from_icon_name("lxtaz-welcome", GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(logo), 64);
    gtk_box_pack_start(GTK_BOX(head), logo, FALSE, FALSE, 0);
    GtkWidget *htext = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_valign(htext, GTK_ALIGN_CENTER);
    GtkWidget *title = gtk_label_new(NULL);
    char *t = g_strdup_printf(_("Welcome to SliTaz %s"), rel);
    char *m = g_markup_printf_escaped("<span size='x-large' weight='bold'>%s</span>", t);
    gtk_label_set_markup(GTK_LABEL(title), m);
    g_free(m);
    g_free(t);
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    GtkWidget *tag = gtk_label_new(_("Small, fast and yours. Here is where to start."));
    gtk_widget_set_halign(tag, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(htext), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(htext), tag, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(head), htext, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), head, FALSE, FALSE, 8);

    /* Action buttons, only for what this flavor ships. */
    for (size_t i = 0; i < G_N_ELEMENTS(entries); i++) {
        const Entry *e = &entries[i];
        char *path = g_find_program_in_path(e->bin);
        if (path && (!e->live_only || live))
            gtk_box_pack_start(GTK_BOX(box), entry_button(e), FALSE, FALSE, 0);
        else if (dbg())
            g_printerr("lxtaz-welcome: skip '%s'\n", e->label);
        g_free(path);
    }

    /* Help on the web. Release notes only for a numbered release. */
    gtk_box_pack_start(GTK_BOX(box),
        gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 6);
    GtkWidget *help = gtk_label_new(NULL);
    m = g_markup_printf_escaped("<b>%s</b>", _("Help and community"));
    gtk_label_set_markup(GTK_LABEL(help), m);
    g_free(m);
    gtk_widget_set_halign(help, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), help, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        help_link(_("Forum:"), "https://maille.slitaz.org/", browser), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        help_link(_("Documentation:"), "https://doc.slitaz.org/", browser), FALSE, FALSE, 0);
    if (g_ascii_isdigit(rel[0])) {
        char *url = g_strdup_printf(
            "https://www.slitaz.org/en/doc/releases/%s/relnotes.en.html", rel);
        gtk_box_pack_start(GTK_BOX(box),
            help_link(_("Release notes:"), url, browser), FALSE, FALSE, 0);
        g_free(url);
    }

    /* Bottom row: startup choice and Close. */
    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *check = gtk_check_button_new_with_label(_("Show at startup"));
    char *f = hide_file();
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check),
        !g_file_test(f, G_FILE_TEST_EXISTS));
    g_free(f);
    g_signal_connect(check, "toggled", G_CALLBACK(on_startup_toggled), NULL);
    gtk_box_pack_start(GTK_BOX(bottom), check, FALSE, FALSE, 0);
    GtkWidget *close = gtk_button_new_with_label(_("Close"));
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_widget_destroy), win);
    gtk_box_pack_end(GTK_BOX(bottom), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), bottom, FALSE, FALSE, 10);

    g_free(rel);
    gtk_widget_show_all(win);
    gtk_widget_grab_focus(close);
}

static void usage(void) {
    g_printerr("%s\n",
        _("Usage: lxtaz-welcome [--autostart]\n"
          "  --autostart shows nothing if \"Show at startup\" was unticked."));
}

int main(int argc, char *argv[]) {
    g_setenv("NO_AT_BRIDGE", "1", TRUE); /* no a11y bus on SliTaz, avoids warning */
    /* Same locale fallback as lxtaz-logout: a LANG the C library does not
     * ship makes GTK warn on every start. */
    if (!setlocale(LC_ALL, "")) {
        unsetenv("LANG");
        unsetenv("LC_ALL");
        unsetenv("LANGUAGE");
        setlocale(LC_ALL, "C");
    }
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);

    gboolean autostart = FALSE;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--autostart") == 0) {
            autostart = TRUE;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage();
            return 0;
        } else {
            usage();
            return 1;
        }
    }

    if (autostart) {
        char *f = hide_file();
        gboolean hidden = g_file_test(f, G_FILE_TEST_EXISTS);
        g_free(f);
        if (hidden)
            return 0;
    }

    gtk_init(&argc, &argv);
    build_window();
    gtk_main();
    return 0;
}
