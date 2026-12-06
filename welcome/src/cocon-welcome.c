/* cocon-welcome — SliTaz first-login welcome window (GTK3).
 *
 * One window, two grids of big buttons pointing new users at the right
 * tools (packages, settings, installer, terminal, bug report) and at
 * help (pocket guide, handbook, forum, release notes). No doc inside: the
 * Pocket guide button opens the local page of the slitaz-pocket-guide
 * package through the `browser` wrapper (session language, text pager
 * without a browser), the Documentation button the local handbook when
 * the slitaz-handbook package is installed; doc.slitaz.org otherwise.
 *
 * Usage:
 *   cocon-welcome              show the window
 *   cocon-welcome --autostart  same, unless "Show at startup" was unticked
 *                              (XDG autostart entry uses this)
 *
 * A button only shows when its program is installed, "Install SliTaz"
 * only on a live system. Web buttons show their address and are only
 * clickable when a browser handles https.
 * Startup choice: ~/.config/cocon/welcome-hide exists = do not autostart.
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
#define GETTEXT_PACKAGE "cocon-welcome"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif
/* Local handbook (slitaz-handbook package): index.html, translations in
 * <lang>/index.html. */
/* Local pocket guide (slitaz-pocket-guide package), translations in
 * pocket-guide.<lang>.html: picked by the browser wrapper. */
#ifndef POCKET_GUIDE
#define POCKET_GUIDE "/usr/share/doc/slitaz/pocket-guide.html"
#endif
#ifndef HANDBOOK_DIR
#define HANDBOOK_DIR "/usr/share/doc/slitaz-handbook/handbook"
#endif

typedef struct {
    const char *label;
    const char *desc;
    const char *icon;
    const char *cmd;   /* command line run on click */
    const char *bin;   /* program that must be in PATH for the button to show */
    gboolean live_only;
} Entry;

typedef struct {
    const char *label;
    const char *desc;
    const char *icon;
    const char *url;
    const char *local; /* directory with a local copy, preferred to url */
} Link;

static const Entry entries[] = {
    { N_("Install software"),
      N_("Browse and add thousands of packages"),
      "spk", "tazbox su spk-gui", "spk-gui", FALSE },
    { N_("Settings"),
      N_("Network, users, language, hardware... Quick settings: Ctrl+Super"),
      "trame-gui", "tazbox su trame-gui", "trame-gui", FALSE },
    { N_("Install SliTaz"),
      N_("Copy this live system to a disk or a USB key"),
      "cocon-install", "tazbox su tazinst-gtk", "tazinst-gtk", TRUE },
    { N_("Terminal"),
      N_("The command line, su for admin tasks"),
      "cocon-terminal", "terminal", "terminal", FALSE },
    { N_("Report a problem"),
      N_("Something broken? Tell us in two clicks"),
      "filature-report", "filature-report-gtk", "filature-report-gtk", FALSE },
    { N_("Manage files"),
      N_("Browse and open files"),
      "cocon-files", "cocon-files", "cocon-files", FALSE },
};

static const Link guide = {
    N_("Pocket guide"),
    N_("SliTaz essentials on one page, works offline"),
    "cocon-guide", "https://doc.slitaz.org/pocket/", POCKET_GUIDE };

static const Link links[] = {
    { N_("Documentation"),
      N_("Handbook, guides and how-tos"),
      "cocon-help", "https://doc.slitaz.org/", HANDBOOK_DIR },
    { N_("Forum"),
      N_("Ask questions, help each other"),
      "cocon-forum", "https://maille.slitaz.org/", NULL },
};

static gboolean dbg(void) {
    return getenv("COCON_WELCOME_DEBUG") != NULL;
}

static char *hide_file(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "welcome-hide", NULL);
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

/* `tazbox su CMD` runs through cocon-su when installed (doas, the admin's
 * own password), like the dock and the dash. */
static void on_entry_clicked(GtkButton *b, gpointer u) {
    (void)b;
    const Entry *e = u;
    GError *err = NULL;
    char *su = g_str_has_prefix(e->cmd, "tazbox su ")
        ? g_find_program_in_path("cocon-su") : NULL;
    char *cmd = su ? g_strconcat("cocon-su ", e->cmd + 10, NULL)
        : g_strdup(e->cmd);
    if (dbg())
        g_printerr("cocon-welcome: run '%s'\n", cmd);
    if (!g_spawn_command_line_async(cmd, &err)) {
        g_printerr("cocon-welcome: %s\n", err->message);
        g_error_free(err);
    }
    g_free(cmd);
    g_free(su);
}

/* Local copy of a link: <dir>/<lang>/index.html for the session language
 * ("fr_FR.UTF-8", "fr_FR", "fr"...), else <dir>/index.html (English).
 * NULL when not installed, a path to free otherwise. */
static char *local_index(const char *dir) {
    for (const char * const *l = g_get_language_names(); *l; l++) {
        char *f = g_build_filename(dir, *l, "index.html", NULL);
        if (g_file_test(f, G_FILE_TEST_IS_REGULAR))
            return f;
        g_free(f);
    }
    char *f = g_build_filename(dir, "index.html", NULL);
    if (g_file_test(f, G_FILE_TEST_IS_REGULAR))
        return f;
    g_free(f);
    return NULL;
}

/* Always the web browser (the https handler), also for a local page:
 * the default handler of an HTML file may be an editor. */
static void on_link_clicked(GtkButton *b, gpointer u) {
    (void)b;
    const char *where = u;
    GError *err = NULL;
    char *uri = where[0] == '/' ? g_filename_to_uri(where, NULL, NULL)
        : g_strdup(where);
    GAppInfo *app = g_app_info_get_default_for_uri_scheme("https");
    if (dbg())
        g_printerr("cocon-welcome: open '%s'\n", uri ? uri : where);
    if (app && uri) {
        GList l = { uri, NULL, NULL };
        if (!g_app_info_launch_uris(app, &l, NULL, &err)) {
            g_printerr("cocon-welcome: %s\n", err->message);
            g_error_free(err);
        }
    }
    if (app)
        g_object_unref(app);
    g_free(uri);
}

/* Local pocket guide: through the browser wrapper, which opens the page
 * in the session language and falls back to a text pager. */
static void on_guide_clicked(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    char *argv[] = { "browser", "file://" POCKET_GUIDE, NULL };
    GError *err = NULL;
    if (dbg())
        g_printerr("cocon-welcome: run 'browser file://%s'\n", POCKET_GUIDE);
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
            NULL, NULL, NULL, &err)) {
        g_printerr("cocon-welcome: %s\n", err->message);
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

/* Korean wraps at spaces, but Pango breaks between any two Hangul
 * syllables, so a description can split in the middle of a word.
 * Glue Hangul to its neighbours with U+2060 WORD JOINER (Pango 1.42
 * has no allow_breaks attribute). Other scripts are left as they are:
 * Chinese and Japanese do break between characters. */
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

/* Big button: icon on the left, bold label over a smaller description. */
static GtkWidget *item_button(const char *label, const char *desc, const char *icon) {
    GtkWidget *b = gtk_button_new();
    gtk_widget_set_size_request(b, -1, 64);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(row), 6);
    GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 32);
    gtk_box_pack_start(GTK_BOX(row), img, FALSE, FALSE, 0);

    GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
    GtkWidget *title = gtk_label_new(NULL);
    char *m = g_markup_printf_escaped("<b>%s</b>", label);
    gtk_label_set_markup(GTK_LABEL(title), m);
    g_free(m);
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    char *kd = keep_words(desc);
    GtkWidget *d = gtk_label_new(kd);
    g_free(kd);
    gtk_widget_set_halign(d, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(d), TRUE);
    /* A wrapping label asks for its whole text width: cap it, or the
     * homogeneous grid doubles the longest description. */
    gtk_label_set_max_width_chars(GTK_LABEL(d), 27);
    gtk_label_set_xalign(GTK_LABEL(d), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(d), "dim-label");
    gtk_box_pack_start(GTK_BOX(text), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(text), d, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), text, TRUE, TRUE, 0);

    gtk_container_add(GTK_CONTAINER(b), row);
    return b;
}

/* Web button: the address (or the path of a local page) shows under the
 * description, so it can be typed elsewhere when no browser is installed
 * (button then insensitive). */
static GtkWidget *link_button(const char *label, const char *desc,
        const char *icon, const char *url, gboolean browser) {
    char *d = g_strdup_printf("%s\n%s", desc, url);
    GtkWidget *b = item_button(label, d, icon);
    g_free(d);
    if (browser)
        g_signal_connect_data(b, "clicked", G_CALLBACK(on_link_clicked),
            g_strdup(url), (GClosureNotify)g_free, 0);
    else
        gtk_widget_set_sensitive(b, FALSE);
    return b;
}

/* Section title over a 2-column grid. */
static GtkWidget *section(GtkWidget *box, const char *name) {
    GtkWidget *l = gtk_label_new(NULL);
    char *m = g_markup_printf_escaped("<b>%s</b>", name);
    gtk_label_set_markup(GTK_LABEL(l), m);
    g_free(m);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 4);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    return grid;
}

static void grid_add(GtkWidget *grid, GtkWidget *w, int *n) {
    gtk_grid_attach(GTK_GRID(grid), w, *n % 2, *n / 2, 1, 1);
    (*n)++;
}

/* Height left for the sections once the title bar, header and bottom row
 * are counted: on a small screen they scroll, Close stays visible. */
static int sections_max_height(GtkWidget *win) {
    GdkDisplay *d = gtk_widget_get_display(win);
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    GdkRectangle area;
    if (!m)
        m = gdk_display_get_monitor(d, 0);
    if (!m)
        return -1;
    gdk_monitor_get_workarea(m, &area);
    return MAX(area.height - 280, 200);
}

/* Size the scrolled area on its content, measured at the natural width: a
 * wrapping label would otherwise ask for the height of its narrowest layout. */
static void fit_sections(GtkWidget *scroll, GtkWidget *sections, int max_height) {
    int w, h;
    gtk_widget_get_preferred_width(scroll, NULL, &w);
    gtk_widget_get_preferred_height_for_width(sections, w, NULL, &h);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),
        max_height > 0 ? MIN(h, max_height) : h);
}

static gboolean dbg_size(gpointer u) {
    int w, h;
    gtk_window_get_size(GTK_WINDOW(u), &w, &h);
    g_printerr("cocon-welcome: window %dx%d\n", w, h);
    return G_SOURCE_REMOVE;
}

static void build_window(void) {
    static char relnotes[128];
    char *rel = slitaz_release();
    gboolean live = is_live();
    gboolean browser = have_browser();
    if (dbg())
        g_printerr("cocon-welcome: release=%s live=%d browser=%d\n",
                   rel, live, browser);

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(win, "cocon-welcome");
    gtk_window_set_title(GTK_WINDOW(win), _("Welcome to SliTaz"));
    gtk_window_set_icon_name(GTK_WINDOW(win), "cocon-welcome");
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(box), 28);
    gtk_container_add(GTK_CONTAINER(win), box);

    /* Header: icon, title with the release, tagline. */
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
    GtkWidget *logo = gtk_image_new_from_icon_name("cocon-welcome", GTK_ICON_SIZE_DIALOG);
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

    /* Sections scroll only if the screen is too small for them. */
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_NONE);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    GtkWidget *sections = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(scroll), sections);
    gtk_viewport_set_shadow_type(GTK_VIEWPORT(gtk_bin_get_child(GTK_BIN(scroll))),
        GTK_SHADOW_NONE);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    /* Tools, only for what this flavor ships. */
    GtkWidget *grid = section(sections, _("Get started"));
    int n = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(entries); i++) {
        const Entry *e = &entries[i];
        char *path = g_find_program_in_path(e->bin);
        if (path && (!e->live_only || live)) {
            GtkWidget *b = item_button(_(e->label), _(e->desc), e->icon);
            g_signal_connect(b, "clicked", G_CALLBACK(on_entry_clicked), (gpointer)e);
            grid_add(grid, b, &n);
        } else if (dbg()) {
            g_printerr("cocon-welcome: skip '%s'\n", e->label);
        }
        g_free(path);
    }

    /* Help. The pocket guide first: local page when installed (clickable
     * even without a browser), its web copy otherwise. Release notes only
     * for a numbered release. */
    grid = section(sections, _("Help and community"));
    n = 0;
    char *wrapper = g_find_program_in_path("browser");
    gboolean pocket = wrapper && g_file_test(POCKET_GUIDE, G_FILE_TEST_IS_REGULAR);
    g_free(wrapper);
    if (dbg())
        g_printerr("cocon-welcome: %s local=%s\n", POCKET_GUIDE,
                   pocket ? "yes" : "no");
    if (pocket) {
        char *d = g_strdup_printf("%s\n%s", _(guide.desc), POCKET_GUIDE);
        GtkWidget *b = item_button(_(guide.label), d, guide.icon);
        g_free(d);
        g_signal_connect(b, "clicked", G_CALLBACK(on_guide_clicked), NULL);
        grid_add(grid, b, &n);
    } else {
        grid_add(grid, link_button(_(guide.label), _(guide.desc),
            guide.icon, guide.url, browser), &n);
    }
    for (size_t i = 0; i < G_N_ELEMENTS(links); i++) {
        char *local = links[i].local ? local_index(links[i].local) : NULL;
        if (dbg() && links[i].local)
            g_printerr("cocon-welcome: %s local=%s\n", links[i].local,
                       local ? local : "no");
        grid_add(grid, link_button(_(links[i].label), _(links[i].desc),
            links[i].icon, local ? local : links[i].url, browser), &n);
        g_free(local);
    }
    if (g_ascii_isdigit(rel[0])) {
        g_snprintf(relnotes, sizeof(relnotes),
            "https://www.slitaz.org/en/doc/releases/%s/relnotes.en.html", rel);
        grid_add(grid, link_button(_("Release notes"),
            _("What is new in this release"), "cocon-news",
            relnotes, browser), &n);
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
    gtk_widget_set_size_request(close, 100, -1);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_widget_destroy), win);
    gtk_box_pack_end(GTK_BOX(bottom), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), bottom, FALSE, FALSE, 12);

    g_free(rel);
    /* Measure before mapping, so the window opens centered at its final size,
     * and focus Close first: focusing a button would scroll the sections. */
    gtk_widget_show_all(scroll);
    fit_sections(scroll, sections, sections_max_height(win));
    gtk_window_set_focus(GTK_WINDOW(win), close);
    gtk_widget_show_all(win);
    if (dbg())
        g_timeout_add(500, dbg_size, win);
}

static void usage(void) {
    g_printerr("%s\n",
        _("Usage: cocon-welcome [--autostart]\n"
          "  --autostart shows nothing if \"Show at startup\" was unticked."));
}

int main(int argc, char *argv[]) {
    g_setenv("NO_AT_BRIDGE", "1", TRUE); /* no a11y bus on SliTaz, avoids warning */
    /* Same locale fallback as cocon-logout: a LANG the C library does not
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
