/* cocon-remote — remote terminal and file copy over SSH (GTK3).
 *
 * One window: saved servers on the left, the selected one on the right
 * (host, user, port, key, extra options, remote path) with two jobs:
 *   - Open Terminal: ssh in a terminal window,
 *   - Send Files / Send Folder / Download: scp in a terminal window.
 * Replaces `tazbox ssh` and scp-box (two yad forms).
 *
 * - Works with dropbear (ssh = dbclient, scp) and with openssh: only the
 *   options both know are used (-p/-P, -i, -r). "Options" is passed as is
 *   to ssh and scp, for the rest (-X with openssh, -J...).
 * - No password is stored or asked here: ssh and scp ask it themselves in
 *   the terminal. Servers go to ~/.config/cocon/remote.conf (0600), saved
 *   on each connection or copy, newest first.
 * - The command runs from a small script in $XDG_RUNTIME_DIR, given to
 *   `terminal -e` as one word: the SliTaz wrapper splits -e arguments, so
 *   paths with spaces only survive inside the script. The script removes
 *   itself, and waits for Enter after a copy or a failed connection.
 *
 * Usage: cocon-remote [user@]host[:port]   (prefills the form)
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, dropbear or openssh.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-remote"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID   "org.slitaz.cocon.remote"
#define MAX_SAVED 30

static GtkApplication *g_app;
static GtkWidget *g_win, *g_list, *g_forget;
static GtkWidget *e_host, *e_user, *e_port, *e_key, *e_opts, *e_path;
static gchar *g_conf;           /* ~/.config/cocon/remote.conf */
static gboolean g_filling;      /* form filled from the list: no reselect */

static gboolean dbg(void) {
    return g_getenv("COCON_REMOTE_DEBUG") != NULL;
}

/* ---------- saved servers ----------
 *
 * One group per server, named user@host or user@host:port, keys host,
 * user, port, key, options, path. Group order = most recent first. */

static gchar *entry_text(GtkWidget *e) {
    return g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(e))));
}

static gchar *server_name(const char *user, const char *host, int port) {
    return port == 22 ? g_strdup_printf("%s@%s", user, host)
                      : g_strdup_printf("%s@%s:%d", user, host, port);
}

static GKeyFile *conf_load(void) {
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, g_conf, G_KEY_FILE_NONE, NULL))
        return kf;
    /* first run: take the hosts scp-box remembered */
    gchar *old = g_build_filename(g_get_user_config_dir(), "scpbox", "hosts", NULL);
    gchar *data = NULL;
    if (g_file_get_contents(old, &data, NULL, NULL)) {
        gchar **l = g_strsplit(data, "\n", -1);
        for (int i = 0; l[i]; i++) {
            gchar *h = g_strstrip(l[i]);
            if (!*h || strchr(h, '[') || strchr(h, ']')) continue;
            gchar *n = server_name(g_get_user_name(), h, 22);
            if (!g_key_file_has_group(kf, n)) {
                g_key_file_set_string(kf, n, "host", h);
                g_key_file_set_string(kf, n, "user", g_get_user_name());
                g_key_file_set_integer(kf, n, "port", 22);
            }
            g_free(n);
        }
        g_strfreev(l);
        g_free(data);
    }
    g_free(old);
    return kf;
}

static void conf_save(GKeyFile *kf) {
    gchar *dir = g_path_get_dirname(g_conf);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GError *e = NULL;
    if (!g_key_file_save_to_file(kf, g_conf, &e)) {
        g_printerr("cocon-remote: %s\n", e->message);
        g_error_free(e);
    }
    g_chmod(g_conf, 0600);
}

static void list_fill(const char *select);

/* Store the form as the most recent server */
static void form_save(void) {
    gchar *host = entry_text(e_host), *user = entry_text(e_user);
    gchar *key = entry_text(e_key), *opts = entry_text(e_opts);
    gchar *path = entry_text(e_path);
    int port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(e_port));
    gchar *name = server_name(user, host, port);

    GKeyFile *old = conf_load(), *kf = g_key_file_new();
    g_key_file_set_string(kf, name, "host", host);
    g_key_file_set_string(kf, name, "user", user);
    g_key_file_set_integer(kf, name, "port", port);
    g_key_file_set_string(kf, name, "key", key);
    g_key_file_set_string(kf, name, "options", opts);
    g_key_file_set_string(kf, name, "path", path);
    gchar **groups = g_key_file_get_groups(old, NULL);
    int n = 1;
    for (int i = 0; groups[i] && n < MAX_SAVED; i++) {
        if (!strcmp(groups[i], name)) continue;
        gchar **keys = g_key_file_get_keys(old, groups[i], NULL, NULL);
        for (int k = 0; keys && keys[k]; k++) {
            gchar *v = g_key_file_get_value(old, groups[i], keys[k], NULL);
            g_key_file_set_value(kf, groups[i], keys[k], v);
            g_free(v);
        }
        g_strfreev(keys);
        n++;
    }
    g_strfreev(groups);
    conf_save(kf);
    g_key_file_free(old);
    g_key_file_free(kf);
    list_fill(name);
    g_free(name); g_free(host); g_free(user);
    g_free(key); g_free(opts); g_free(path);
}

static void form_fill(GKeyFile *kf, const char *name) {
    gchar *s;
    g_filling = TRUE;
#define SET(e, k, def) \
    s = g_key_file_get_string(kf, name, k, NULL); \
    gtk_entry_set_text(GTK_ENTRY(e), s ? s : def); g_free(s);
    SET(e_host, "host", "");
    SET(e_user, "user", g_get_user_name());
    SET(e_key, "key", "");
    SET(e_opts, "options", "");
    SET(e_path, "path", "");
#undef SET
    int port = g_key_file_get_integer(kf, name, "port", NULL);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(e_port), port > 0 ? port : 22);
    g_filling = FALSE;
}

static void on_row_selected(GtkListBox *lb, GtkListBoxRow *row, gpointer u) {
    (void)lb; (void)u;
    gtk_widget_set_sensitive(g_forget, row != NULL);
    if (!row || g_filling) return;
    GKeyFile *kf = conf_load();
    form_fill(kf, g_object_get_data(G_OBJECT(row), "name"));
    g_key_file_free(kf);
}

static void list_fill(const char *select) {
    GList *old = gtk_container_get_children(GTK_CONTAINER(g_list));
    for (GList *l = old; l; l = l->next)
        gtk_widget_destroy(l->data);
    g_list_free(old);

    GKeyFile *kf = conf_load();
    gchar **groups = g_key_file_get_groups(kf, NULL);
    for (int i = 0; groups[i]; i++) {
        GtkWidget *row = gtk_list_box_row_new();
        g_object_set_data_full(G_OBJECT(row), "name", g_strdup(groups[i]), g_free);
        GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_container_set_border_width(GTK_CONTAINER(b), 6);
        /* cocon tile from cocon-icons, the theme's server icon without it */
        GtkWidget *img = gtk_image_new_from_icon_name(
            gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), "cocon-server")
                ? "cocon-server" : "network-server", GTK_ICON_SIZE_DND);
        gtk_image_set_pixel_size(GTK_IMAGE(img), 32);
        gtk_box_pack_start(GTK_BOX(b), img, FALSE, FALSE, 0);
        GtkWidget *lab = gtk_label_new(groups[i]);
        gtk_label_set_xalign(GTK_LABEL(lab), 0);
        gtk_label_set_ellipsize(GTK_LABEL(lab), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(b), lab, TRUE, TRUE, 0);
        gtk_container_add(GTK_CONTAINER(row), b);
        gtk_container_add(GTK_CONTAINER(g_list), row);
        if (select && !strcmp(select, groups[i])) {
            g_filling = TRUE;   /* the form already holds it */
            gtk_list_box_select_row(GTK_LIST_BOX(g_list), GTK_LIST_BOX_ROW(row));
            g_filling = FALSE;
        }
    }
    gtk_widget_set_sensitive(g_forget,
        gtk_list_box_get_selected_row(GTK_LIST_BOX(g_list)) != NULL);
    g_strfreev(groups);
    g_key_file_free(kf);
    gtk_widget_show_all(g_list);
}

static void on_new(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    gtk_list_box_unselect_all(GTK_LIST_BOX(g_list));
    GKeyFile *kf = g_key_file_new();
    form_fill(kf, "-");
    g_key_file_free(kf);
    gtk_widget_grab_focus(e_host);
}

static void on_remove(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_list));
    if (!row) return;
    GKeyFile *kf = conf_load();
    g_key_file_remove_group(kf, g_object_get_data(G_OBJECT(row), "name"), NULL);
    conf_save(kf);
    g_key_file_free(kf);
    list_fill(NULL);
}

/* ---------- running ssh / scp in a terminal ---------- */

static void error_dialog(const char *title, const char *text) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(g_win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", title);
    if (text)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", text);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

/* Same terminal as Cocon Files: files.conf [files] terminal, or the
 * SliTaz `terminal` wrapper. */
static gchar *terminal_cmd(void) {
    GKeyFile *kf = g_key_file_new();
    gchar *p = g_build_filename(g_get_user_config_dir(), "cocon", "files.conf", NULL);
    gchar *t = NULL;
    if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL))
        t = g_key_file_get_string(kf, "files", "terminal", NULL);
    g_key_file_free(kf);
    g_free(p);
    if (!t || !*t) {
        g_free(t);
        t = g_strdup("terminal");
    }
    return t;
}

/* Common ssh/scp options from the form, as shell words.
 * port_flag: "-p" for ssh, "-P" for scp. */
static void add_opts(GString *s, const char *port_flag) {
    int port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(e_port));
    if (port != 22)
        g_string_append_printf(s, " %s %d", port_flag, port);
    gchar *key = entry_text(e_key);
    if (*key) {
        gchar *q = g_shell_quote(key);
        g_string_append_printf(s, " -i %s", q);
        g_free(q);
    }
    gchar *opts = entry_text(e_opts);
    if (*opts)
        g_string_append_printf(s, " %s", opts);   /* user words, unquoted */
    g_free(key);
    g_free(opts);
}

static gchar *target(void) {
    gchar *host = entry_text(e_host), *user = entry_text(e_user);
    gchar *t = *user ? g_strdup_printf("%s@%s", user, host) : g_strdup(host);
    g_free(host);
    g_free(user);
    return t;
}

/* Write the script and start the terminal on it.
 * hold_always: wait for Enter even when the command succeeded. */
static void run_in_terminal(const char *cmd, gboolean hold_always) {
    gchar *done = g_shell_quote(_("Done."));
    gchar *fail = g_shell_quote(_("Failed, exit code"));
    gchar *enter = g_shell_quote(_("Press Enter to close."));
    gchar *show = g_shell_quote(cmd);
    gchar *script = g_strdup_printf(
        "#!/bin/sh\n"
        "rm -f \"$0\"\n"
        "printf '$ %%s\\n\\n' %s\n"
        "%s\n"
        "st=$?\n"
        "%s"
        "echo\n"
        "if [ $st -eq 0 ]; then echo %s; else echo %s $st; fi\n"
        "printf '%%s ' %s; read x\n",
        show, cmd, hold_always ? "" : "[ $st -eq 0 ] && exit 0\n",
        done, fail, enter);
    g_free(done); g_free(fail); g_free(enter); g_free(show);

    /* private runtime dir (falls back to the cache dir without one) */
    GError *e = NULL;
    gchar *path = g_build_filename(g_get_user_runtime_dir(), "cocon-remote-XXXXXX.sh", NULL);
    int fd = g_mkstemp_full(path, O_WRONLY, 0700);
    if (fd < 0 || write(fd, script, strlen(script)) < 0) {
        error_dialog(_("Could not start the command"), g_strerror(errno));
        if (fd >= 0) {
            close(fd);
            g_unlink(path);
        }
        g_free(path);
        g_free(script);
        return;
    }
    close(fd);
    g_free(script);
    if (dbg())
        g_printerr("cocon-remote: %s: %s\n", path, cmd);

    gchar *term = terminal_cmd();
    gchar **targv = NULL;
    if (g_shell_parse_argv(term, NULL, &targv, &e)) {
        int n = g_strv_length(targv);
        gchar **argv = g_new0(gchar *, n + 3);
        for (int i = 0; i < n; i++) argv[i] = targv[i];
        argv[n] = "-e";
        argv[n + 1] = path;
        if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
            error_dialog(_("Could not open a terminal"), e->message);
            g_unlink(path);
        }
        g_free(argv);
    } else {
        error_dialog(_("Could not open a terminal"), e->message);
        g_unlink(path);
    }
    g_clear_error(&e);
    g_strfreev(targv);
    g_free(term);
    g_free(path);
}

static gboolean form_ok(void) {
    gchar *host = entry_text(e_host);
    gboolean ok = *host && !strchr(host, ' ');
    g_free(host);
    if (!ok) {
        error_dialog(_("No server"), _("Type the name or the address of the server."));
        gtk_widget_grab_focus(e_host);
    }
    return ok;
}

static void on_terminal(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    if (!form_ok()) return;
    form_save();
    GString *s = g_string_new("ssh");
    add_opts(s, "-p");
    gchar *t = target(), *q = g_shell_quote(t);
    g_string_append_printf(s, " %s", q);
    run_in_terminal(s->str, FALSE);
    g_free(t); g_free(q);
    g_string_free(s, TRUE);
}

/* Remote side of a copy: user@host:path (empty path = remote home) */
static gchar *remote_spec(void) {
    gchar *t = target(), *path = entry_text(e_path);
    gchar *spec = g_strdup_printf("%s:%s", t, path);
    gchar *q = g_shell_quote(spec);
    g_free(t); g_free(path); g_free(spec);
    return q;
}

static GSList *choose(const char *title, GtkFileChooserAction act, gboolean multi) {
    GtkWidget *d = gtk_file_chooser_dialog_new(title, GTK_WINDOW(g_win), act,
        _("_Cancel"), GTK_RESPONSE_CANCEL, _("_Select"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(d), multi);
    gtk_file_chooser_set_local_only(GTK_FILE_CHOOSER(d), TRUE);
    GSList *l = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT)
        l = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d));
    gtk_widget_destroy(d);
    return l;
}

static void send(gboolean folder) {
    if (!form_ok()) return;
    GSList *files = folder
        ? choose(_("Folder to Send"), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, FALSE)
        : choose(_("Files to Send"), GTK_FILE_CHOOSER_ACTION_OPEN, TRUE);
    if (!files) return;
    form_save();
    GString *s = g_string_new("scp -r");
    add_opts(s, "-P");
    for (GSList *l = files; l; l = l->next) {
        gchar *q = g_shell_quote(l->data);
        g_string_append_printf(s, " %s", q);
        g_free(q);
    }
    gchar *r = remote_spec();
    g_string_append_printf(s, " %s", r);
    run_in_terminal(s->str, TRUE);
    g_free(r);
    g_slist_free_full(files, g_free);
    g_string_free(s, TRUE);
}

static void on_send_files(GtkButton *b, gpointer u) { (void)b; (void)u; send(FALSE); }
static void on_send_folder(GtkButton *b, gpointer u) { (void)b; (void)u; send(TRUE); }

static void on_download(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    if (!form_ok()) return;
    gchar *path = entry_text(e_path);
    gboolean empty = !*path;
    g_free(path);
    if (empty) {
        error_dialog(_("No remote path"),
                     _("Type the path of the file or folder to download."));
        gtk_widget_grab_focus(e_path);
        return;
    }
    GSList *dir = choose(_("Download To"), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, FALSE);
    if (!dir) return;
    form_save();
    GString *s = g_string_new("scp -r");
    add_opts(s, "-P");
    gchar *r = remote_spec(), *q = g_shell_quote(dir->data);
    g_string_append_printf(s, " %s %s", r, q);
    run_in_terminal(s->str, TRUE);
    g_free(r); g_free(q);
    g_slist_free_full(dir, g_free);
    g_string_free(s, TRUE);
}

/* ---------- window ---------- */

static const char *CSS =
    ".section { font-weight: bold; margin-top: 14px; }\n"
    ".detail { opacity: 0.65; font-size: 0.9em; }\n"
    "#cocon-remote list row { padding: 2px 6px; }\n";

static void on_key_browse(GtkEntry *e, GtkEntryIconPosition pos, GdkEvent *ev, gpointer u) {
    (void)pos; (void)ev; (void)u;
    GtkWidget *d = gtk_file_chooser_dialog_new(_("SSH Key"), GTK_WINDOW(g_win),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        _("_Cancel"), GTK_RESPONSE_CANCEL, _("_Select"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_show_hidden(GTK_FILE_CHOOSER(d), TRUE);
    gchar *ssh = g_build_filename(g_get_home_dir(), ".ssh", NULL);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(d),
        g_file_test(ssh, G_FILE_TEST_IS_DIR) ? ssh : g_get_home_dir());
    g_free(ssh);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        gchar *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
        gtk_entry_set_text(e, f);
        g_free(f);
    }
    gtk_widget_destroy(d);
}

static GtkWidget *section(GtkWidget *grid, int *row, const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "section");
    gtk_grid_attach(GTK_GRID(grid), l, 0, (*row)++, 2, 1);
    return l;
}

static GtkWidget *field(GtkWidget *grid, int *row, const char *label, GtkWidget *w) {
    GtkWidget *l = gtk_label_new_with_mnemonic(label);
    gtk_label_set_xalign(GTK_LABEL(l), 1);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), w);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    gtk_widget_set_hexpand(w, TRUE);
    gtk_grid_attach(GTK_GRID(grid), l, 0, *row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), w, 1, (*row)++, 1, 1);
    return w;
}

static GtkWidget *hint(GtkWidget *grid, int *row, const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 50);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "detail");
    gtk_grid_attach(GTK_GRID(grid), l, 1, (*row)++, 1, 1);
    return l;
}

static GtkWidget *button(const char *label, const char *icon, GCallback cb) {
    GtkWidget *b = gtk_button_new_with_mnemonic(label);
    gtk_button_set_image(GTK_BUTTON(b),
        gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON));
    gtk_button_set_always_show_image(GTK_BUTTON(b), TRUE);
    g_signal_connect(b, "clicked", cb, NULL);
    return b;
}

static void on_host_activate(GtkEntry *e, gpointer u) {
    (void)e; (void)u;
    on_terminal(NULL, NULL);
}

static void win_build(void) {
    GtkCssProvider *p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p, CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(p);

    g_win = gtk_application_window_new(g_app);
    gtk_widget_set_name(g_win, "cocon-remote");
    gtk_window_set_title(GTK_WINDOW(g_win), _("Remote Connection"));
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "cocon-remote");
    gtk_window_set_default_size(GTK_WINDOW(g_win), 760, -1);
    gtk_window_set_position(GTK_WINDOW(g_win), GTK_WIN_POS_CENTER);

    GtkWidget *hb = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hb), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(hb), _("Remote Connection"));
    gtk_header_bar_set_subtitle(GTK_HEADER_BAR(hb), _("Terminal and file copy over SSH"));
    gtk_window_set_titlebar(GTK_WINDOW(g_win), hb);

    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_container_add(GTK_CONTAINER(g_win), h);

    /* left: saved servers */
    GtkWidget *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(side, 230, -1);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    g_list = gtk_list_box_new();
    GtkWidget *ph = gtk_label_new(_("No saved server"));
    gtk_style_context_add_class(gtk_widget_get_style_context(ph), "dim-label");
    gtk_widget_show(ph);
    gtk_list_box_set_placeholder(GTK_LIST_BOX(g_list), ph);
    g_signal_connect(g_list, "row-selected", G_CALLBACK(on_row_selected), NULL);
    gtk_container_add(GTK_CONTAINER(sw), g_list);
    gtk_box_pack_start(GTK_BOX(side), sw, TRUE, TRUE, 0);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "inline-toolbar");
    GtkWidget *add = gtk_button_new_from_icon_name("list-add-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(add, _("New server"));
    g_signal_connect(add, "clicked", G_CALLBACK(on_new), NULL);
    g_forget = gtk_button_new_from_icon_name("list-remove-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(g_forget, _("Forget this server"));
    g_signal_connect(g_forget, "clicked", G_CALLBACK(on_remove), NULL);
    gtk_box_pack_start(GTK_BOX(bar), add, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), g_forget, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(side), bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), side, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);

    /* right: the server and the jobs */
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 8);
    gtk_grid_set_column_spacing(GTK_GRID(g), 12);
    gtk_container_set_border_width(GTK_CONTAINER(g), 18);
    int r = 0;
    GtkWidget *first = section(g, &r, _("Server"));
    gtk_widget_set_margin_top(first, 0);
    e_host = field(g, &r, _("_Host"), gtk_entry_new());
    gtk_entry_set_placeholder_text(GTK_ENTRY(e_host), _("name or address"));
    g_signal_connect(e_host, "activate", G_CALLBACK(on_host_activate), NULL);
    e_user = field(g, &r, _("_User"), gtk_entry_new());
    gtk_entry_set_text(GTK_ENTRY(e_user), g_get_user_name());
    e_port = gtk_spin_button_new_with_range(1, 65535, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(e_port), 22);
    GtkWidget *pb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(pb), e_port, FALSE, FALSE, 0);
    field(g, &r, _("_Port"), pb);
    gtk_label_set_mnemonic_widget(GTK_LABEL(gtk_grid_get_child_at(GTK_GRID(g), 0, r - 1)), e_port);
    e_key = field(g, &r, _("SSH _key"), gtk_entry_new());
    gtk_entry_set_placeholder_text(GTK_ENTRY(e_key), _("optional, default keys otherwise"));
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(e_key), GTK_ENTRY_ICON_SECONDARY,
        "document-open-symbolic");
    gtk_entry_set_icon_tooltip_text(GTK_ENTRY(e_key), GTK_ENTRY_ICON_SECONDARY, _("Choose a key"));
    g_signal_connect(e_key, "icon-press", G_CALLBACK(on_key_browse), NULL);
    e_opts = field(g, &r, _("_Options"), gtk_entry_new());
    gtk_entry_set_placeholder_text(GTK_ENTRY(e_opts), _("extra ssh and scp options"));
    hint(g, &r, _("The password is asked in the terminal and never saved."));

    GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *bt = button(_("Open _Terminal"), "cocon-remote", G_CALLBACK(on_terminal));
    /* the app tile: 16 px is too small for its prompt, buttons hold 20 */
    gtk_image_set_pixel_size(GTK_IMAGE(gtk_button_get_image(GTK_BUTTON(bt))), 20);
    gtk_style_context_add_class(gtk_widget_get_style_context(bt), "suggested-action");
    gtk_box_pack_end(GTK_BOX(tb), bt, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g), tb, 1, r++, 1, 1);

    section(g, &r, _("Copy Files"));
    e_path = field(g, &r, _("_Remote path"), gtk_entry_new());
    gtk_entry_set_placeholder_text(GTK_ENTRY(e_path), _("empty = home folder"));
    hint(g, &r, _("Where files are sent to, or the file or folder to download."));
    GtkWidget *cb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_end(GTK_BOX(cb), button(_("_Download…"), "go-down", G_CALLBACK(on_download)),
                     FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(cb), button(_("Send Fo_lder…"), "folder", G_CALLBACK(on_send_folder)),
                     FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(cb), button(_("_Send Files…"), "go-up", G_CALLBACK(on_send_files)),
                     FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g), cb, 1, r++, 1, 1);
    gtk_box_pack_start(GTK_BOX(h), g, TRUE, TRUE, 0);

    list_fill(NULL);
    GtkListBoxRow *row0 = gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_list), 0);
    if (row0) gtk_list_box_select_row(GTK_LIST_BOX(g_list), row0);
    gtk_widget_show_all(g_win);
    gtk_widget_grab_focus(e_host);
}

/* [user@]host[:port] from the command line */
static void prefill(const char *arg) {
    gchar *s = g_strdup(arg), *host = s;
    char *at = strrchr(s, '@');
    gtk_list_box_unselect_all(GTK_LIST_BOX(g_list));
    if (at) {
        *at = 0;
        gtk_entry_set_text(GTK_ENTRY(e_user), s);
        host = at + 1;
    }
    char *colon = strchr(host, ':');
    if (colon && !strchr(colon + 1, ':')) {   /* not an IPv6 address */
        *colon = 0;
        int port = atoi(colon + 1);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(e_port), port > 0 ? port : 22);
    }
    gtk_entry_set_text(GTK_ENTRY(e_host), host);
    g_free(s);
}

static void on_activate(GApplication *app, gpointer u) {
    (void)app; (void)u;
    if (!g_win) win_build();
    gtk_window_present(GTK_WINDOW(g_win));
}

static gint on_cmdline(GApplication *app, GApplicationCommandLine *cl, gpointer u) {
    (void)u;
    int argc;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        g_application_command_line_print(cl,
            "Usage: cocon-remote [[user@]host[:port]]\n");
        g_strfreev(argv);
        return 0;
    }
    on_activate(app, NULL);
    if (argc > 1)
        prefill(argv[1]);
    g_strfreev(argv);
    return 0;
}

int main(int argc, char **argv) {
    /* No accessibility bus on SliTaz: cut the atk bridge before GTK init. */
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);

    g_conf = g_build_filename(g_get_user_config_dir(), "cocon", "remote.conf", NULL);
    g_app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g_app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(g_app, "command-line", G_CALLBACK(on_cmdline), NULL);
    int st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    g_free(g_conf);
    return st;
}
