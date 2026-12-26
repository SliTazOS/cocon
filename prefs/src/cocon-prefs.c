/* cocon-prefs — desktop preferences of Cocon (see ../README.md).
 *
 * - One window, a sidebar, one page per topic; a page shows only when its
 *   tool is installed.
 * - Each tool keeps its own file (panel.conf, dock.conf, files.conf…):
 *   prefs writes only the keys changed, comments and other keys are kept,
 *   the tools reload their file live. No "Apply" button.
 * - A first user file starts as a copy of /etc/xdg/cocon/<file> so the
 *   system (ISO, flavor) defaults are kept.
 * - `cocon-prefs <page>` opens on a page; `cocon-prefs --apply` sets the
 *   mouse, keyboard and touchpad at login (autostart, no window);
 *   `cocon-prefs --dm-set KEY=VALUE…` is the root side of the Login page.
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, glib, X11.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <locale.h>
#include <pwd.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>

#define APP_ID      "org.slitaz.cocon.prefs"
#define THEME_DARK  "SliTaz-Dark"
#define SYS_DIR     "/etc/xdg/cocon"

static GtkApplication *g_app;
static GtkWidget *g_win, *g_stack;
static gboolean g_syncing;          /* widgets set from files: no write back */

/* ---------- files ---------- */

static char *user_conf(const char *name) {
    return g_build_filename(g_get_user_config_dir(), "cocon", name, NULL);
}

static gboolean have(const char *prog) {
    char *p = g_find_program_in_path(prog);
    g_free(p);
    return p != NULL;
}

static gboolean list_has(char **l, const char *s) {
    for (int i = 0; l && l[i]; i++)
        if (!strcmp(l[i], s)) return TRUE;
    return FALSE;
}

static void spawn(const char *cmd) {
    GError *e = NULL;
    if (!g_spawn_command_line_async(cmd, &e)) {
        g_printerr("cocon-prefs: %s: %s\n", cmd, e->message);
        g_error_free(e);
    }
}

/* the user file, else the system one, else empty */
static GKeyFile *kf_open(const char *user, const char *sys) {
    GKeyFile *kf = g_key_file_new();
    int fl = G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS;
    if (!g_key_file_load_from_file(kf, user, fl, NULL) && sys)
        g_key_file_load_from_file(kf, sys, fl, NULL);
    return kf;
}

/* Written in place, not through a temporary file renamed over it (what
 * g_file_set_contents does): the tools watch their file with WATCH_MOVES
 * and an atomic rename reaches them as RENAMED, an event cocon-panel and
 * cocon-dock ignore. In place gives CHANGES_DONE, like a text editor. */
static gboolean file_write(const char *path, const char *data) {
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    FILE *fp = fopen(path, "w");
    gboolean ok = fp && fputs(data, fp) >= 0;
    if (fp && fclose(fp) != 0) ok = FALSE;
    if (!ok) g_printerr("cocon-prefs: cannot write %s\n", path);
    return ok;
}

static void kf_save(GKeyFile *kf, const char *path) {
    char *data = g_key_file_to_data(kf, NULL, NULL);
    file_write(path, data);
    g_free(data);
}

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

/* One setting: a key in a tool's file. `name` is the file in
 * ~/.config/cocon (and /etc/xdg/cocon), or an absolute user path with
 * `sys` as its system copy. */
typedef struct {
    const char *name, *sys, *group, *key;
    int def;                         /* boolean or integer default */
} Key;

static char *key_user(const Key *k) {
    return k->name[0] == '/' ? g_strdup(k->name) : user_conf(k->name);
}

static char *key_sys(const Key *k) {
    if (k->sys) return g_strdup(k->sys);
    return k->name[0] == '/' ? NULL : g_build_filename(SYS_DIR, k->name, NULL);
}

static GKeyFile *key_open(const Key *k, char **user) {
    char *sys = key_sys(k);
    *user = key_user(k);
    GKeyFile *kf = kf_open(*user, sys);
    g_free(sys);
    return kf;
}

/* boolean: TRUE/FALSE, or `boolean` itself when the key is missing and
 * `boolean` is not TRUE (lets a caller tell "not set" apart) */
static int key_get(const Key *k, int boolean) {
    char *user;
    GKeyFile *kf = key_open(k, &user);
    int def = boolean == TRUE ? k->def : boolean;
    int v = boolean ? kf_bool(kf, k->group, k->key, def)
                    : kf_int(kf, k->group, k->key, k->def);
    g_key_file_free(kf);
    g_free(user);
    return v;
}

static void key_set(const Key *k, gboolean boolean, int v) {
    char *user;
    GKeyFile *kf = key_open(k, &user);
    if (boolean) g_key_file_set_boolean(kf, k->group, k->key, v);
    else g_key_file_set_integer(kf, k->group, k->key, v);
    kf_save(kf, user);
    g_key_file_free(kf);
    g_free(user);
}

static char *key_get_string(const Key *k) {
    char *user;
    GKeyFile *kf = key_open(k, &user);
    char *v = g_key_file_get_string(kf, k->group, k->key, NULL);
    g_key_file_free(kf);
    g_free(user);
    return v;
}

static void key_set_string(const Key *k, const char *v) {
    char *user;
    GKeyFile *kf = key_open(k, &user);
    g_key_file_set_string(kf, k->group, k->key, v);
    kf_save(kf, user);
    g_key_file_free(kf);
    g_free(user);
}

/* ---------- page layout ---------- */

/* A page: scrolled column of sections; a section: bold title over a
 * framed list of rows (title + optional detail on the left, control on
 * the right). */
static GtkWidget *page_new(const char *id, const char *title, GtkWidget **box) {
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(*box, 32);
    gtk_widget_set_margin_end(*box, 32);
    gtk_widget_set_margin_top(*box, 18);
    gtk_widget_set_margin_bottom(*box, 24);
    gtk_container_add(GTK_CONTAINER(sw), *box);
    gtk_stack_add_titled(GTK_STACK(g_stack), sw, id, title);
    return sw;
}

static GtkWidget *section(GtkWidget *box, const char *title) {
    GtkWidget *l = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "section");
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    GtkWidget *fr = gtk_frame_new(NULL);
    gtk_container_add(GTK_CONTAINER(fr), list);
    gtk_box_pack_start(GTK_BOX(box), fr, FALSE, FALSE, 0);
    return list;
}

static GtkWidget *row(GtkWidget *list, const char *title, const char *detail,
                      GtkWidget *ctl) {
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_widget_set_margin_start(h, 14);
    gtk_widget_set_margin_end(h, 14);
    gtk_widget_set_margin_top(h, 10);
    gtk_widget_set_margin_bottom(h, 10);
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
    GtkWidget *t = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(t), 0);
    gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0);
    if (detail) {
        GtkWidget *d = gtk_label_new(detail);
        gtk_label_set_xalign(GTK_LABEL(d), 0);
        gtk_label_set_line_wrap(GTK_LABEL(d), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(d), 48);
        gtk_style_context_add_class(gtk_widget_get_style_context(d), "detail");
        gtk_box_pack_start(GTK_BOX(v), d, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
    if (ctl) {
        gtk_widget_set_valign(ctl, GTK_ALIGN_CENTER);
        gtk_box_pack_end(GTK_BOX(h), ctl, FALSE, FALSE, 0);
    }
    gtk_container_add(GTK_CONTAINER(list), h);
    return h;
}

/* a switch bound to a boolean key */
static void on_key_switch(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps;
    if (g_syncing) return;
    key_set(u, TRUE, gtk_switch_get_active(GTK_SWITCH(o)));
}

static GtkWidget *key_switch(const Key *k) {
    GtkWidget *s = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(s), key_get(k, TRUE));
    g_signal_connect(s, "notify::active", G_CALLBACK(on_key_switch), (gpointer)k);
    return s;
}

/* a spin button bound to an integer key */
static void on_key_spin(GtkSpinButton *b, gpointer u) {
    if (g_syncing) return;
    key_set(u, FALSE, gtk_spin_button_get_value_as_int(b));
}

static GtkWidget *key_spin(const Key *k, int min, int max, int step) {
    GtkWidget *s = gtk_spin_button_new_with_range(min, max, step);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), CLAMP(key_get(k, FALSE), min, max));
    g_signal_connect(s, "value-changed", G_CALLBACK(on_key_spin), (gpointer)k);
    return s;
}

static void on_run(GtkButton *b, gpointer u) {
    (void)b;
    spawn(u);
}

static GtkWidget *run_button(const char *label, const char *cmd) {
    GtkWidget *b = gtk_button_new_with_label(label);
    g_signal_connect(b, "clicked", G_CALLBACK(on_run), (gpointer)cmd);
    return b;
}

/* ---------- Appearance ---------- */

static GtkWidget *g_light_btn, *g_dark_btn;

static gboolean theme_is_dark(void) {
    char *name = NULL;
    g_object_get(gtk_settings_get_default(), "gtk-theme-name", &name, NULL);
    gboolean dark = name && g_str_has_prefix(name, THEME_DARK);
    g_free(name);
    return dark;
}

/* Accent: cocon-ctrl names the theme of an accent <theme>-<rrggbb>, the
 * SliTaz orange keeps the plain name. The dots show the one in use. */
static const struct { const char *hex, *name; } accents[] = {
    { "#fcaf3e", N_("SliTaz orange") }, { "#3584e4", N_("Blue") },
    { "#2ec27e", N_("Green") },         { "#9141ac", N_("Purple") },
    { "#8c1d40", N_("Burgundy") },      { "#6d7380", N_("Slate") },
};
#define N_ACCENTS G_N_ELEMENTS(accents)
static GtkWidget *g_accent_dot[N_ACCENTS];

static int accent_current(void) {
    char *name = NULL;
    g_object_get(gtk_settings_get_default(), "gtk-theme-name", &name, NULL);
    const char *dash = name ? strrchr(name, '-') : NULL;
    int cur = 0;
    if (dash && strlen(dash + 1) == 6)
        for (unsigned i = 1; i < N_ACCENTS; i++)
            if (!g_ascii_strcasecmp(dash + 1, accents[i].hex + 1))
                cur = i;
    g_free(name);
    return cur;
}

static gboolean on_dot_draw(GtkWidget *w, cairo_t *cr, gpointer u) {
    int i = GPOINTER_TO_INT(u);
    double cx = gtk_widget_get_allocated_width(w) / 2.0;
    double cy = gtk_widget_get_allocated_height(w) / 2.0;
    GdkRGBA c;
    gdk_rgba_parse(&c, accents[i].hex);
    if (i == accent_current()) {           /* ring in the text color */
        GdkRGBA fg;
        gtk_style_context_get_color(gtk_widget_get_style_context(w),
                                    gtk_widget_get_state_flags(w), &fg);
        gdk_cairo_set_source_rgba(cr, &fg);
        cairo_set_line_width(cr, 2);
        cairo_arc(cr, cx, cy, 13, 0, 2 * G_PI);
        cairo_stroke(cr);
    }
    gdk_cairo_set_source_rgba(cr, &c);
    cairo_arc(cr, cx, cy, 10, 0, 2 * G_PI);
    cairo_fill(cr);
    return FALSE;
}

static void accent_sync(void) {
    for (unsigned i = 0; i < N_ACCENTS; i++)
        if (g_accent_dot[i]) gtk_widget_queue_draw(g_accent_dot[i]);
}

static void on_accent(GtkButton *b, gpointer u) {
    (void)b;
    int i = GPOINTER_TO_INT(u);
    if (i == accent_current()) return;
    /* argv, not a command line: a word starting with # is a comment there */
    char *argv[] = { "cocon-ctrl", "--accent", (char *)(i ? accents[i].hex : "default"), NULL };
    GError *e = NULL;
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
        g_printerr("cocon-prefs: cocon-ctrl: %s\n", e->message);
        g_error_free(e);
    }
}

static GtkWidget *accent_dots(void) {
    GtkWidget *bb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    for (unsigned i = 0; i < N_ACCENTS; i++) {
        GtkWidget *b = gtk_button_new();
        gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
        gtk_widget_set_tooltip_text(b, _(accents[i].name));
        GtkWidget *d = gtk_drawing_area_new();
        gtk_widget_set_size_request(d, 30, 30);
        g_signal_connect(d, "draw", G_CALLBACK(on_dot_draw), GINT_TO_POINTER(i));
        gtk_container_add(GTK_CONTAINER(b), d);
        g_signal_connect(b, "clicked", G_CALLBACK(on_accent), GINT_TO_POINTER(i));
        gtk_box_pack_start(GTK_BOX(bb), b, FALSE, FALSE, 0);
        g_accent_dot[i] = d;
    }
    return bb;
}

/* follows cocon-ctrl too: the theme reaches us through xsettings */
static void style_sync(void) {
    gboolean dark = theme_is_dark();
    g_syncing = TRUE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_dark_btn), dark);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_light_btn), !dark);
    g_syncing = FALSE;
}

static void wall_sync(void);

static void on_theme_notify(GObject *o, GParamSpec *ps, gpointer u) {
    (void)o; (void)ps; (void)u;
    if (g_dark_btn) style_sync();
    accent_sync();
    wall_sync();                          /* "(in use)" follows the mode */
}

/* one implementation of the dark mode: cocon-ctrl's (GTK2/3, icons,
 * Openbox, terminals, per-theme wallpaper) */
static void on_style(GtkToggleButton *b, gpointer u) {
    if (g_syncing) return;
    if (!gtk_toggle_button_get_active(b)) {      /* stays pressed */
        g_syncing = TRUE;
        gtk_toggle_button_set_active(b, TRUE);
        g_syncing = FALSE;
        return;
    }
    gboolean dark = GPOINTER_TO_INT(u);
    g_syncing = TRUE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dark ? g_light_btn : g_dark_btn), FALSE);
    g_syncing = FALSE;
    spawn(dark ? "cocon-ctrl --theme dark" : "cocon-ctrl --theme light");
}

/* Wallpaper: one per mode. cocon-ctrl keeps the [desktop] keys of
 * files.conf in use for the current mode and saves each mode in
 * <key>-dark / <key>-light, swapped on a theme switch. The mode in use
 * writes both (Cocon Files redraws at once), the other one only its
 * slot. All three keys of a mode are written together: ctrl takes a slot
 * only when its image exists or its placement is "color". */
#define WALL_DIR "/usr/share/cocon/wallpapers"
static const char *wall_keys[] = { "wallpaper", "wallpaper-mode", "background" };
static const char *wall_modes[] = { "fill", "fit", "center", "tile", "stretch", "color" };

typedef struct {
    gboolean dark;
    GtkWidget *file, *mode, *bg, *title;
} Wall;
static Wall g_walls[2];               /* [0] light, [1] dark */

static char *wall_key(const Wall *w, int i, gboolean slot) {
    return slot ? g_strdup_printf("%s-%s", wall_keys[i], w->dark ? "dark" : "light")
                : g_strdup(wall_keys[i]);
}

/* the mode in use reads the live keys, the other its slot; packaged
 * defaults (ctrl's) when unset */
static char *wall_get(GKeyFile *kf, const Wall *w, int i) {
    gboolean slot = w->dark != theme_is_dark();
    char *k = wall_key(w, i, slot);
    char *v = g_key_file_get_string(kf, "desktop", k, NULL);
    g_free(k);
    if (v && *v) return v;
    g_free(v);
    if (i == 0) return g_strdup(w->dark ? WALL_DIR "/slitaz-dark.jpg" : WALL_DIR "/slitaz-light.jpg");
    if (i == 1) return g_strdup("fill");
    return g_strdup(w->dark ? "#0b0d10" : "#000000");
}

static void wall_sync(void) {
    if (!g_walls[0].file) return;
    char *path = user_conf("files.conf"), *sys = g_build_filename(SYS_DIR, "files.conf", NULL);
    GKeyFile *kf = kf_open(path, sys);
    gboolean dark = theme_is_dark();
    g_syncing = TRUE;
    for (int n = 0; n < 2; n++) {
        Wall *w = &g_walls[n];
        char *v = wall_get(kf, w, 0);
        if (g_file_test(v, G_FILE_TEST_EXISTS))
            gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(w->file), v);
        else
            gtk_file_chooser_unselect_all(GTK_FILE_CHOOSER(w->file));
        g_free(v);
        v = wall_get(kf, w, 1);
        if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(w->mode), v))
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(w->mode), "fill");
        g_free(v);
        v = wall_get(kf, w, 2);
        GdkRGBA rgba;
        if (!gdk_rgba_parse(&rgba, v)) gdk_rgba_parse(&rgba, "#000000");
        gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(w->bg), &rgba);
        g_free(v);
        gtk_label_set_text(GTK_LABEL(w->title), w->dark == dark
            ? (w->dark ? _("Dark mode (in use)") : _("Light mode (in use)"))
            : (w->dark ? _("Dark mode") : _("Light mode")));
    }
    g_syncing = FALSE;
    g_key_file_free(kf);
    g_free(sys);
    g_free(path);
}

static void wall_save(Wall *w) {
    if (g_syncing) return;
    char *v[3];
    v[0] = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(w->file));
    v[1] = g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(w->mode)));
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(w->bg), &c);
    v[2] = g_strdup_printf("#%02x%02x%02x", (int)(c.red * 255 + .5),
                           (int)(c.green * 255 + .5), (int)(c.blue * 255 + .5));
    char *path = user_conf("files.conf"), *sys = g_build_filename(SYS_DIR, "files.conf", NULL);
    GKeyFile *kf = kf_open(path, sys);
    gboolean live = w->dark == theme_is_dark();
    for (int i = 0; i < 3; i++) {
        if (!v[i]) continue;
        char *k = wall_key(w, i, TRUE);
        g_key_file_set_string(kf, "desktop", k, v[i]);
        g_free(k);
        if (live) g_key_file_set_string(kf, "desktop", wall_keys[i], v[i]);
    }
    kf_save(kf, path);
    g_key_file_free(kf);
    g_free(sys);
    g_free(path);
    for (int i = 0; i < 3; i++) g_free(v[i]);
}

static void on_wall_changed(GtkWidget *wd, gpointer u) {
    (void)wd;
    wall_save(u);
}

static void wall_section(GtkWidget *box, Wall *w) {
    GtkWidget *list = section(box, "");
    /* the section title is the label just packed before the frame */
    GList *ch = gtk_container_get_children(GTK_CONTAINER(box));
    w->title = g_list_nth_data(ch, g_list_length(ch) - 2);
    g_list_free(ch);
    w->file = gtk_file_chooser_button_new(_("Choose a wallpaper"), GTK_FILE_CHOOSER_ACTION_OPEN);
    GtkFileFilter *ff = gtk_file_filter_new();
    gtk_file_filter_set_name(ff, _("Images"));
    gtk_file_filter_add_pixbuf_formats(ff);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(w->file), ff);
    if (g_file_test(WALL_DIR, G_FILE_TEST_IS_DIR))
        gtk_file_chooser_add_shortcut_folder(GTK_FILE_CHOOSER(w->file), WALL_DIR, NULL);
    gtk_widget_set_size_request(w->file, 220, -1);
    row(list, _("Image"), NULL, w->file);
    w->mode = gtk_combo_box_text_new();
    const char *labels[] = { N_("Fill"), N_("Fit"), N_("Center"), N_("Tile"),
                             N_("Stretch"), N_("Color only") };
    for (int i = 0; i < 6; i++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(w->mode), wall_modes[i], _(labels[i]));
    row(list, _("Placement"), NULL, w->mode);
    w->bg = gtk_color_button_new();
    row(list, _("Background color"), _("Around the image, or alone"), w->bg);
}

/* cocon-ctrl swaps the wallpaper with the theme: follow files.conf */
static void on_files_conf(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent e, gpointer u) {
    (void)m; (void)f; (void)o; (void)u;
    if (e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT || e == G_FILE_MONITOR_EVENT_CREATED)
        wall_sync();
}

/* ---------- fonts and cursor (gtk-3.0/settings.ini) ----------
 * The GTK settings of the user: cocon-session publishes them as
 * XSETTINGS and follows the file, so a change reaches the running
 * applications at once (GTK2 ones too). Theme and icons stay with the
 * light/dark mode of cocon-ctrl. */

static char *gtk_ini(void) {
    return g_build_filename(g_get_user_config_dir(), "gtk-3.0", "settings.ini", NULL);
}

static char *gset_get(const char *key, const char *def) {
    char *path = gtk_ini();
    GKeyFile *kf = kf_open(path, "/etc/xdg/gtk-3.0/settings.ini");
    char *v = g_key_file_get_string(kf, "Settings", key, NULL);
    g_key_file_free(kf);
    g_free(path);
    if (v) g_strstrip(v);
    if (!v || !*v) { g_free(v); v = g_strdup(def); }
    return v;
}

/* the user file is created from the system one on the first change */
static void gset_set(const char *key, const char *val) {
    char *path = gtk_ini();
    GKeyFile *kf = kf_open(path, "/etc/xdg/gtk-3.0/settings.ini");
    g_key_file_set_string(kf, "Settings", key, val);
    kf_save(kf, path);
    g_key_file_free(kf);
    g_free(path);
}

static void on_font_set(GtkFontButton *b, gpointer u) {
    (void)u;
    char *f = gtk_font_chooser_get_font(GTK_FONT_CHOOSER(b));
    if (f) gset_set("gtk-font-name", f);
    g_free(f);
}

static void on_antialias(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps; (void)u;
    gset_set("gtk-xft-antialias", gtk_switch_get_active(GTK_SWITCH(o)) ? "1" : "0");
}

static const char *hint_ids[] = { "hintnone", "hintslight", "hintmedium", "hintfull", NULL };
static const char *rgba_ids[] = { "none", "rgb", "bgr", "vrgb", "vbgr", NULL };

static void on_hinting(GtkComboBox *c, gpointer u) {
    (void)u;
    const char *id = gtk_combo_box_get_active_id(c);
    if (!id) return;
    gset_set("gtk-xft-hinting", strcmp(id, "hintnone") ? "1" : "0");
    gset_set("gtk-xft-hintstyle", id);
}

static void on_rgba(GtkComboBox *c, gpointer u) {
    (void)u;
    const char *id = gtk_combo_box_get_active_id(c);
    if (id) gset_set("gtk-xft-rgba", id);
}

static GtkWidget *id_combo(const char **ids, const char **labels, const char *cur) {
    GtkWidget *c = gtk_combo_box_text_new();
    for (int i = 0; ids[i]; i++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), ids[i], _(labels[i]));
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), cur))
        gtk_combo_box_set_active(GTK_COMBO_BOX(c), 0);
    return c;
}

static void fonts_section(GtkWidget *box) {
    static const char *hint_names[] = { N_("None"), N_("Slight"), N_("Medium"), N_("Full") };
    static const char *rgba_names[] = { N_("None"), N_("RGB (most screens)"), N_("BGR"),
        N_("Vertical RGB"), N_("Vertical BGR") };
    GtkWidget *list = section(box, _("Fonts"));

    char *font = gset_get("gtk-font-name", "DejaVu Sans 11");
    GtkWidget *fb = gtk_font_button_new_with_font(font);
    g_free(font);
    g_signal_connect(fb, "font-set", G_CALLBACK(on_font_set), NULL);
    row(list, _("Interface font"), _("Menus, buttons and window text"), fb);

    char *aa = gset_get("gtk-xft-antialias", "1");
    GtkWidget *sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(sw), strcmp(aa, "0") && strcmp(aa, "false"));
    g_free(aa);
    g_signal_connect(sw, "notify::active", G_CALLBACK(on_antialias), NULL);
    row(list, _("Smooth edges"), _("Antialiasing"), sw);

    char *hint = gset_get("gtk-xft-hintstyle", "hintfull");
    char *hinting = gset_get("gtk-xft-hinting", "1");
    if (!strcmp(hinting, "0") || !strcmp(hinting, "false")) {
        g_free(hint);
        hint = g_strdup("hintnone");
    }
    GtkWidget *hc = id_combo(hint_ids, hint_names, hint);
    g_free(hint);
    g_free(hinting);
    g_signal_connect(hc, "changed", G_CALLBACK(on_hinting), NULL);
    row(list, _("Hinting"), _("Fits the letters to the pixel grid: sharper, less faithful"), hc);

    char *rgba = gset_get("gtk-xft-rgba", "none");
    GtkWidget *rc = id_combo(rgba_ids, rgba_names, rgba);
    g_free(rgba);
    g_signal_connect(rc, "changed", G_CALLBACK(on_rgba), NULL);
    row(list, _("Subpixel"), _("Order of the color dots of the screen; none for a projector or a CRT"), rc);
}

static void on_cursor_theme(GtkComboBox *c, gpointer u) {
    (void)u;
    const char *id = gtk_combo_box_get_active_id(c);
    if (id) gset_set("gtk-cursor-theme-name", id);
}

static void on_cursor_size(GtkComboBox *c, gpointer u) {
    (void)u;
    const char *id = gtk_combo_box_get_active_id(c);
    if (id) gset_set("gtk-cursor-theme-size", id);
}

/* Cursor themes: icon theme folders with a cursors/ directory */
static void cursor_scan(GtkComboBoxText *c, GHashTable *seen, const char *dir) {
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *n;
    if (!d) return;
    while ((n = g_dir_read_name(d))) {
        char *cur = g_build_filename(dir, n, "cursors", NULL);
        if (strcmp(n, "default") && g_file_test(cur, G_FILE_TEST_IS_DIR)
            && !g_hash_table_contains(seen, n)) {
            char *idx = g_build_filename(dir, n, "index.theme", NULL);
            GKeyFile *kf = g_key_file_new();
            char *name = NULL;
            if (g_key_file_load_from_file(kf, idx, G_KEY_FILE_KEEP_TRANSLATIONS, NULL))
                name = g_key_file_get_locale_string(kf, "Icon Theme", "Name", NULL, NULL);
            g_hash_table_add(seen, g_strdup(n));
            gtk_combo_box_text_append(c, n, name && *name ? name : n);
            g_free(name);
            g_key_file_free(kf);
            g_free(idx);
        }
        g_free(cur);
    }
    g_dir_close(d);
}

static void cursor_section(GtkWidget *box) {
    GtkWidget *list = section(box, _("Cursor"));
    GtkWidget *tc = gtk_combo_box_text_new();
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    char *home = g_build_filename(g_get_home_dir(), ".icons", NULL);
    char *local = g_build_filename(g_get_user_data_dir(), "icons", NULL);
    cursor_scan(GTK_COMBO_BOX_TEXT(tc), seen, home);
    cursor_scan(GTK_COMBO_BOX_TEXT(tc), seen, local);
    cursor_scan(GTK_COMBO_BOX_TEXT(tc), seen, "/usr/share/icons");
    g_free(home);
    g_free(local);
    g_hash_table_destroy(seen);
    char *theme = gset_get("gtk-cursor-theme-name", "");
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(tc), theme) && *theme) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(tc), theme, theme);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(tc), theme);
    }
    g_free(theme);
    g_signal_connect(tc, "changed", G_CALLBACK(on_cursor_theme), NULL);
    row(list, _("Theme"), _("The desktop and the window frames follow at the next login"), tc);

    static const char *sizes[] = { "16", "18", "24", "32", "48", NULL };
    char *size = gset_get("gtk-cursor-theme-size", "18");
    GtkWidget *sc = gtk_combo_box_text_new();
    for (int i = 0; sizes[i]; i++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sc), sizes[i], sizes[i]);
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(sc), size)) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sc), size, size);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(sc), size);
    }
    g_free(size);
    g_signal_connect(sc, "changed", G_CALLBACK(on_cursor_size), NULL);
    row(list, _("Size"), NULL, sc);
}

static void page_appearance(void) {
    GtkWidget *box;
    page_new("appearance", _("Appearance"), &box);

    if (have("cocon-ctrl")) {
        GtkWidget *list = section(box, _("Style"));
        GtkWidget *bb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_style_context_add_class(gtk_widget_get_style_context(bb), "linked");
        g_light_btn = gtk_toggle_button_new_with_label(_("Light"));
        g_dark_btn = gtk_toggle_button_new_with_label(_("Dark"));
        gtk_box_pack_start(GTK_BOX(bb), g_light_btn, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(bb), g_dark_btn, FALSE, FALSE, 0);
        style_sync();
        g_signal_connect(g_light_btn, "toggled", G_CALLBACK(on_style), GINT_TO_POINTER(0));
        g_signal_connect(g_dark_btn, "toggled", G_CALLBACK(on_style), GINT_TO_POINTER(1));
        g_signal_connect(gtk_settings_get_default(), "notify::gtk-theme-name",
                         G_CALLBACK(on_theme_notify), NULL);
        row(list, _("Mode"), _("Windows, icons, panel and terminals"), bb);
        row(list, _("Accent"), _("Selections, menus and highlights"), accent_dots());
    }

    if (have("cocon-files")) {
        g_walls[1].dark = TRUE;
        wall_section(box, &g_walls[1]);
        wall_section(box, &g_walls[0]);
        wall_sync();
        for (int n = 0; n < 2; n++) {
            g_signal_connect(g_walls[n].file, "file-set", G_CALLBACK(on_wall_changed), &g_walls[n]);
            g_signal_connect(g_walls[n].mode, "changed", G_CALLBACK(on_wall_changed), &g_walls[n]);
            g_signal_connect(g_walls[n].bg, "color-set", G_CALLBACK(on_wall_changed), &g_walls[n]);
        }

        char *path = user_conf("files.conf");
        GFile *f = g_file_new_for_path(path);
        GFileMonitor *mon = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
        if (mon) g_signal_connect(mon, "changed", G_CALLBACK(on_files_conf), NULL);
        g_object_unref(f);
        g_free(path);
    }

    fonts_section(box);
    cursor_section(box);
}

/* ---------- Panel ---------- */

static const Key K_P_HEIGHT = { "panel.conf", NULL, "panel", "height", 30 };
static const Key K_P_OPACITY = { "panel.conf", NULL, "panel", "opacity", 100 };
static const Key K_P_BOTTOM = { "panel.conf", NULL, "panel", "bottom", FALSE };
static const Key K_P_DATE = { "panel.conf", NULL, "clock", "date", TRUE };
static const Key K_P_SECONDS = { "panel.conf", NULL, "clock", "seconds", FALSE };
static const Key K_P_WEEKS = { "panel.conf", NULL, "clock", "weeks", FALSE };
static const Key K_P_RIGHT = { "panel.conf", NULL, "clock", "right", FALSE };
static const Key K_P_TITLES = { "panel.conf", NULL, "windows", "titles", TRUE };
static const Key K_P_ALLDESK = { "panel.conf", NULL, "windows", "all-desktops", FALSE };
static const Key K_P_NOTIFY = { "panel.conf", NULL, "notify", "enabled", TRUE };
static const Key K_P_TIMEOUT = { "panel.conf", NULL, "notify", "timeout", 5 };
static const Key K_P_TRAY_ICON = { "panel.conf", NULL, "tray", "icon-size", 18 };

typedef struct {
    GtkWidget *spin;
    GtkWidget *unit;
} TraySizeUI;

static int tray_height_px(void) {
    return CLAMP(key_get(&K_P_HEIGHT, FALSE), 24, 48);
}

static void tray_size_apply_range(TraySizeUI *u, gboolean percent) {
    gint max = percent ? 100 : MAX(16, tray_height_px() - 6);
    gint min = percent ? 10 : 16;
    gtk_spin_button_set_range(GTK_SPIN_BUTTON(u->spin), min, max);
}

static void tray_size_write(TraySizeUI *u) {
    if (g_syncing) return;
    int v = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(u->spin));
    gboolean percent = gtk_combo_box_get_active(GTK_COMBO_BOX(u->unit)) == 1;
    char *value = percent ? g_strdup_printf("%d%%", v) : g_strdup_printf("%dpx", v);
    key_set_string(&K_P_TRAY_ICON, value);
    g_free(value);
}

static void on_tray_size_spin(GtkSpinButton *b, gpointer data) {
    (void)b;
    tray_size_write(data);
}

static void on_tray_size_unit(GtkComboBox *c, gpointer data) {
    TraySizeUI *u = data;
    gboolean percent = gtk_combo_box_get_active(c) == 1;
    int old = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(u->spin));
    int height = tray_height_px();
    g_syncing = TRUE;
    tray_size_apply_range(u, percent);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(u->spin),
        percent ? (int)(old * 100.0 / height + 0.5) : (int)(height * old / 100.0 + 0.5));
    g_syncing = FALSE;
    tray_size_write(u);
}

static GtkWidget *tray_size_control(void) {
    TraySizeUI *u = g_new0(TraySizeUI, 1);
    char *value = key_get_string(&K_P_TRAY_ICON);
    gboolean percent = value && strchr(value, '%') != NULL;
    int n = value ? atoi(value) : 18;
    if (n <= 0) n = 18;
    u->spin = gtk_spin_button_new_with_range(16, 42, 1);
    u->unit = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(u->unit), _("Pixels"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(u->unit), _("Percent of panel height"));
    g_syncing = TRUE;
    gtk_combo_box_set_active(GTK_COMBO_BOX(u->unit), percent ? 1 : 0);
    tray_size_apply_range(u, percent);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(u->spin), CLAMP(n, percent ? 10 : 16, percent ? 100 : 42));
    g_syncing = FALSE;
    g_free(value);
    g_signal_connect(u->spin, "value-changed", G_CALLBACK(on_tray_size_spin), u);
    g_signal_connect(u->unit, "changed", G_CALLBACK(on_tray_size_unit), u);
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(h), u->spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), u->unit, FALSE, FALSE, 0);
    return h;
}

static void page_panel(void) {
    GtkWidget *box, *list;
    page_new("panel", _("Panel"), &box);
    list = section(box, _("Panel"));
    row(list, _("Height"), _("In pixels"), key_spin(&K_P_HEIGHT, 24, 48, 2));
    row(list, _("Tray icon size"), NULL, tray_size_control());
    row(list, _("Opacity"), _("0: wallpaper only, 100: opaque"),
        key_spin(&K_P_OPACITY, 0, 100, 5));
    row(list, _("At the bottom"), _("Off: at the top of the screen"),
        key_switch(&K_P_BOTTOM));
    list = section(box, _("Clock"));
    row(list, _("Date"), _("Short date before the time"), key_switch(&K_P_DATE));
    row(list, _("Seconds"), NULL, key_switch(&K_P_SECONDS));
    row(list, _("Week numbers"), _("In the calendar"), key_switch(&K_P_WEEKS));
    row(list, _("On the right"), _("Off: at the center of the panel"),
        key_switch(&K_P_RIGHT));
    list = section(box, _("Windows"));
    row(list, _("Window titles"), _("Off: icons only"), key_switch(&K_P_TITLES));
    row(list, _("Windows of every desktop"), NULL, key_switch(&K_P_ALLDESK));
    list = section(box, _("Notifications"));
    row(list, _("Show notifications"),
        _("Off: another notification daemon can be used"), key_switch(&K_P_NOTIFY));
    row(list, _("Duration"), _("Seconds on screen, unless the app sets it"),
        key_spin(&K_P_TIMEOUT, 1, 60, 1));
}

/* ---------- Screen and lock ---------- */

/* lock.conf, read by cocon-lock-watch (inotify: applies at once) and by
 * cocon-logout (lock before suspend). Same defaults as the watcher. */
static const Key K_L_OFF = { "lock.conf", NULL, "screen", "off", 10 };
static const Key K_L_IDLE = { "lock.conf", NULL, "lock", "idle", 10 };
static const Key K_L_SUSPEND = { "lock.conf", NULL, "lock", "suspend", TRUE };

static void page_lock(void) {
    GtkWidget *box, *list;
    page_new("lock", _("Screen and lock"), &box);
    list = section(box, _("Screen"));
    row(list, _("Turn the screen off after"), _("Minutes without input, 0 = never"),
        key_spin(&K_L_OFF, 0, 120, 1));
    list = section(box, _("Session"));
    row(list, _("Lock the session after"),
        _("Minutes without input, 0 = never. Your windows stay open, "
          "your password unlocks"), key_spin(&K_L_IDLE, 0, 120, 1));
    row(list, _("Lock before suspend"), _("From the logout dialog"),
        key_switch(&K_L_SUSPEND));
    row(list, _("Lock now"), _("Also with Super+L"),
        run_button(_("Lock"), "cocon-lock"));
}

/* ---------- Dock ---------- */

static const Key K_D_ON = { "dock.conf", NULL, "dock", "enabled", TRUE };
static const Key K_D_SIZE = { "dock.conf", NULL, "dock", "size", 48 };

/* the running dock only reads "enabled" at start: start or stop it */
static void on_dock_on(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps; (void)u;
    if (g_syncing) return;
    gboolean on = gtk_switch_get_active(GTK_SWITCH(o));
    key_set(&K_D_ON, TRUE, on);
    spawn(on ? "cocon-dock --daemon" : "cocon-dock --quit");
}

/* Favorites: ~/.config/cocon/favorites, one desktop id per line, shared
 * with cocon-dash and cocon-dock (both reload it live). Read like the
 * dock: user file, else /etc/xdg/cocon/favorites (flavor, admin), else
 * /usr/share/cocon/favorites (package), else the built-in list. Ids of
 * apps not installed stay in the file, not shown. */
static const char *DOCK_FAVS[] = {
    "tazterm.desktop", "cocon-files.desktop", "firefox-official.desktop",
    "toile.desktop", "tazhelper.desktop", "filature-report.desktop", NULL
};
#define FAV_ICON 24
static GtkWidget *g_fav_list, *g_fav_cands, *g_fav_search;
static guint g_fav_idle;

static char *fav_path(void) {
    return user_conf("favorites");
}

static GPtrArray *fav_read(void) {
    GPtrArray *ids = g_ptr_array_new_with_free_func(g_free);
    char *p = fav_path(), *c = NULL;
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
        for (int i = 0; DOCK_FAVS[i]; i++)
            g_ptr_array_add(ids, g_strdup(DOCK_FAVS[i]));
        return ids;
    }
    char **lines = g_strsplit(c, "\n", -1);
    g_free(c);
    for (int i = 0; lines[i]; i++) {
        g_strstrip(lines[i]);
        if (!lines[i][0] || lines[i][0] == '#') continue;
        char *base = g_path_get_basename(lines[i]);
        gboolean dup = FALSE;
        for (guint k = 0; k < ids->len; k++)
            if (!strcmp(ids->pdata[k], base)) dup = TRUE;
        if (g_str_has_suffix(base, ".desktop") && !dup)
            g_ptr_array_add(ids, base);
        else
            g_free(base);
    }
    g_strfreev(lines);
    return ids;
}

static void fav_write(GPtrArray *ids) {
    char *p = fav_path();
    GString *s = g_string_new(NULL);
    for (guint i = 0; i < ids->len; i++)
        g_string_append_printf(s, "%s\n", (char *)ids->pdata[i]);
    file_write(p, s->str);
    g_string_free(s, TRUE);
    g_free(p);
}

static gint fav_index(GPtrArray *ids, const char *id) {
    for (guint i = 0; i < ids->len; i++)
        if (!strcmp(ids->pdata[i], id)) return i;
    return -1;
}

/* an app the dock can show (same filter as the dock and the dash) */
static GDesktopAppInfo *fav_app(const char *id) {
    GDesktopAppInfo *a = g_desktop_app_info_new(id);
    if (a && (g_desktop_app_info_get_nodisplay(a)
              || !g_app_info_should_show(G_APP_INFO(a))))
        g_clear_object(&a);
    return a;
}

static void fav_refresh(void);

static gboolean fav_idle(gpointer u) {
    (void)u;
    g_fav_idle = 0;
    fav_refresh();
    return G_SOURCE_REMOVE;
}

/* rebuilt from idle: never under a button of the list being cleared */
static void fav_queue(void) {
    if (!g_fav_idle) g_fav_idle = g_idle_add(fav_idle, NULL);
}

static void on_fav_file(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent e, gpointer u) {
    (void)m; (void)f; (void)o; (void)e; (void)u;
    fav_queue();
}

static void on_fav_add(GtkButton *b, gpointer u) {
    (void)u;
    GPtrArray *ids = fav_read();
    const char *id = g_object_get_data(G_OBJECT(b), "fid");
    if (fav_index(ids, id) < 0) {
        g_ptr_array_add(ids, g_strdup(id));
        fav_write(ids);
    }
    g_ptr_array_free(ids, TRUE);
    fav_queue();
}

static void on_fav_remove(GtkButton *b, gpointer u) {
    (void)u;
    GPtrArray *ids = fav_read();
    gint i = fav_index(ids, g_object_get_data(G_OBJECT(b), "fid"));
    if (i >= 0) {
        g_ptr_array_remove_index(ids, i);
        fav_write(ids);
    }
    g_ptr_array_free(ids, TRUE);
    fav_queue();
}

/* swap with the next shown neighbor (ids of missing apps are skipped) */
static void on_fav_move(GtkButton *b, gpointer u) {
    int dir = GPOINTER_TO_INT(u);
    GPtrArray *ids = fav_read();
    gint i = fav_index(ids, g_object_get_data(G_OBJECT(b), "fid"));
    for (gint j = i + dir; i >= 0 && j >= 0 && j < (gint)ids->len; j += dir) {
        GDesktopAppInfo *a = fav_app(ids->pdata[j]);
        if (!a) continue;
        g_object_unref(a);
        gpointer t = ids->pdata[i];
        ids->pdata[i] = ids->pdata[j];
        ids->pdata[j] = t;
        fav_write(ids);
        break;
    }
    g_ptr_array_free(ids, TRUE);
    fav_queue();
}

static GtkWidget *fav_button(const char *icon, const char *tip, const char *id,
                             GCallback cb, gpointer u) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(b, tip);
    g_object_set_data_full(G_OBJECT(b), "fid", g_strdup(id), g_free);
    g_signal_connect(b, "clicked", cb, u);
    return b;
}

/* a row: app icon, name, then the buttons */
static void fav_row(GtkWidget *list, GDesktopAppInfo *a, GtkWidget *ctl) {
    GtkWidget *h = row(list, g_app_info_get_name(G_APP_INFO(a)), NULL, ctl);
    gtk_widget_set_margin_top(h, 5);
    gtk_widget_set_margin_bottom(h, 5);
    GIcon *gi = g_app_info_get_icon(G_APP_INFO(a));
    GtkWidget *img = gi ? gtk_image_new_from_gicon(gi, GTK_ICON_SIZE_BUTTON)
                        : gtk_image_new_from_icon_name("application-x-executable",
                                                       GTK_ICON_SIZE_BUTTON);
    gtk_image_set_pixel_size(GTK_IMAGE(img), FAV_ICON);
    gtk_box_pack_start(GTK_BOX(h), img, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(h), img, 0);
}

static void list_clear(GtkWidget *list) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(list));
    for (GList *l = kids; l; l = l->next)
        gtk_widget_destroy(l->data);
    g_list_free(kids);
}

static int name_cmp(gconstpointer a, gconstpointer b) {
    return g_utf8_collate(g_app_info_get_name(G_APP_INFO(a)),
                          g_app_info_get_name(G_APP_INFO(b)));
}

/* "Add an application": a search entry over a scrolled list of
 * candidates, each row with a [+] (dock favorites, startup) */
static GtkWidget *app_picker(GtkWidget *box, GtkWidget **search, GCallback refresh) {
    GtkWidget *l = gtk_label_new(_("Add an application"));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "section");
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    *search = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(*search), _("Search applications…"));
    g_signal_connect_swapped(*search, "search-changed", refresh, NULL);
    gtk_box_pack_start(GTK_BOX(box), *search, FALSE, FALSE, 4);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    /* no overlay scrollbar: it covers the [+] buttons */
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(sw), FALSE);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_widget_set_size_request(sw, -1, 240);
    GtkWidget *cands = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(cands), GTK_SELECTION_NONE);
    gtk_container_add(GTK_CONTAINER(sw), cands);
    gtk_box_pack_start(GTK_BOX(box), sw, FALSE, FALSE, 0);
    return cands;
}

/* the apps a picker offers: shown in menus, matching the search */
static gboolean app_offered(GAppInfo *ai, const char *q) {
    const char *id = g_app_info_get_id(ai);
    if (!G_IS_DESKTOP_APP_INFO(ai) || !id
        || g_desktop_app_info_get_nodisplay(G_DESKTOP_APP_INFO(ai))
        || !g_app_info_should_show(ai))
        return FALSE;
    char *n = g_utf8_casefold(g_app_info_get_name(ai), -1);
    gboolean match = strstr(n, q) != NULL;
    g_free(n);
    return match;
}

static void fav_refresh(void) {
    if (!g_fav_list) return;
    GPtrArray *ids = fav_read();
    GPtrArray *shown = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < ids->len; i++) {
        GDesktopAppInfo *a = fav_app(ids->pdata[i]);
        if (a) g_ptr_array_add(shown, a);
    }
    list_clear(g_fav_list);
    for (guint i = 0; i < shown->len; i++) {
        GDesktopAppInfo *a = shown->pdata[i];
        const char *id = g_app_info_get_id(G_APP_INFO(a));
        GtkWidget *ctl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        GtkWidget *up = fav_button("go-up-symbolic", _("Move up"), id,
                                   G_CALLBACK(on_fav_move), GINT_TO_POINTER(-1));
        GtkWidget *down = fav_button("go-down-symbolic", _("Move down"), id,
                                     G_CALLBACK(on_fav_move), GINT_TO_POINTER(1));
        gtk_widget_set_sensitive(up, i > 0);
        gtk_widget_set_sensitive(down, i + 1 < shown->len);
        gtk_box_pack_start(GTK_BOX(ctl), up, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(ctl), down, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(ctl), fav_button("list-remove-symbolic",
            _("Remove from the dock"), id, G_CALLBACK(on_fav_remove), NULL),
            FALSE, FALSE, 0);
        fav_row(g_fav_list, a, ctl);
    }
    if (!shown->len) row(g_fav_list, _("No favorite yet: add one below"), NULL, NULL);
    gtk_widget_show_all(g_fav_list);

    /* candidates: installed apps not in the dock, matching the search */
    list_clear(g_fav_cands);
    char *q = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(g_fav_search)), -1);
    GList *all = g_list_sort(g_app_info_get_all(), name_cmp);
    for (GList *l = all; l; l = l->next) {
        GAppInfo *ai = l->data;
        const char *id = g_app_info_get_id(ai);
        if (!app_offered(ai, q) || fav_index(ids, id) >= 0) continue;
        fav_row(g_fav_cands, G_DESKTOP_APP_INFO(ai), fav_button("list-add-symbolic",
            _("Add to the dock"), id, G_CALLBACK(on_fav_add), NULL));
    }
    g_list_free_full(all, g_object_unref);
    g_free(q);
    gtk_widget_show_all(g_fav_cands);
    g_ptr_array_free(shown, TRUE);
    g_ptr_array_free(ids, TRUE);
}

static void page_dock(void) {
    GtkWidget *box, *list;
    page_new("dock", _("Dock"), &box);
    list = section(box, _("Dock"));
    GtkWidget *on = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(on), key_get(&K_D_ON, TRUE));
    g_signal_connect(on, "notify::active", G_CALLBACK(on_dock_on), NULL);
    row(list, _("Show the dock"), _("At the bottom, hidden when a window covers it"), on);
    row(list, _("Icon size"), _("In pixels"), key_spin(&K_D_SIZE, 32, 96, 8));

    g_fav_list = section(box, _("Favorites"));
    GtkWidget *note = gtk_label_new(_("Shared with the Dash: the same list shows in its Favorites"));
    gtk_label_set_xalign(GTK_LABEL(note), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(note), "detail");
    gtk_box_pack_start(GTK_BOX(box), note, FALSE, FALSE, 2);

    g_fav_cands = app_picker(box, &g_fav_search, G_CALLBACK(fav_refresh));

    char *p = fav_path();
    GFile *f = g_file_new_for_path(p);
    GFileMonitor *m = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
    if (m) g_signal_connect(m, "changed", G_CALLBACK(on_fav_file), NULL);
    g_object_unref(f);
    g_free(p);
    fav_refresh();
}

/* ---------- Applications ---------- */

/* ~/.config/slitaz/applications.conf is a shell file: KEY="value" lines,
 * some followed by fallbacks ("which $TERMINAL || TERMINAL=sakura"). Only
 * the first assignment of a key is rewritten. */

typedef struct {
    const char *key, *category, *label;
} AppKind;

static const AppKind app_kinds[] = {
    { "BROWSER", "WebBrowser", N_("Web browser") },
    { "TERMINAL", "TerminalEmulator", N_("Terminal") },
    { "EDITOR", "TextEditor", N_("Text editor") },
};

static char *apps_conf(void) {
    return g_build_filename(g_get_user_config_dir(), "slitaz", "applications.conf", NULL);
}

static char *apps_text(void) {
    char *c = NULL, *path = apps_conf();
    if (!g_file_get_contents(path, &c, NULL, NULL)
        && !g_file_get_contents("/etc/skel/.config/slitaz/applications.conf", &c, NULL, NULL)
        && !g_file_get_contents("/etc/slitaz/applications.conf", &c, NULL, NULL))
        c = g_strdup("");
    g_free(path);
    return c;
}

static char *apps_get(const char *key) {
    char *c = apps_text(), *v = NULL;
    char **lines = g_strsplit(c, "\n", -1);
    size_t kl = strlen(key);
    for (int i = 0; lines[i] && !v; i++) {
        if (strncmp(lines[i], key, kl) || lines[i][kl] != '=') continue;
        char *s = g_strstrip(g_strdup(lines[i] + kl + 1));
        size_t n = strlen(s);
        if (n >= 2 && s[0] == '"' && s[n - 1] == '"') { s[n - 1] = 0; memmove(s, s + 1, n - 1); }
        v = s;
    }
    g_strfreev(lines);
    g_free(c);
    return v;
}

static void apps_set(const char *key, const char *val) {
    char *c = apps_text();
    char **lines = g_strsplit(c, "\n", -1);
    GString *out = g_string_new(NULL);
    size_t kl = strlen(key);
    gboolean done = FALSE;
    for (int i = 0; lines[i]; i++) {
        if (!lines[i + 1] && !lines[i][0]) break;       /* final newline */
        if (!done && !strncmp(lines[i], key, kl) && lines[i][kl] == '=') {
            g_string_append_printf(out, "%s=\"%s\"\n", key, val);
            done = TRUE;
        } else {
            g_string_append_printf(out, "%s\n", lines[i]);
        }
    }
    if (!done) g_string_append_printf(out, "%s=\"%s\"\n", key, val);
    char *path = apps_conf();
    file_write(path, out->str);
    g_free(path);
    g_string_free(out, TRUE);
    g_strfreev(lines);
    g_free(c);
}

static void on_app_changed(GtkComboBox *c, gpointer u) {
    if (g_syncing) return;
    const char *id = gtk_combo_box_get_active_id(c);
    if (id) apps_set(((const AppKind *)u)->key, id);
}

static int app_cmp(gconstpointer a, gconstpointer b) {
    return g_utf8_collate(g_app_info_get_display_name(*(GAppInfo **)a),
                          g_app_info_get_display_name(*(GAppInfo **)b));
}

/* an entry with options ("firefox-official --private-window") is a variant
 * of the plain one ("firefox-official %u") */
static gboolean app_has_options(GAppInfo *a) {
    const char *cl = g_app_info_get_commandline(a);
    const char *sp = cl ? strchr(cl, ' ') : NULL;
    return sp && strstr(sp, " -") != NULL;
}

/* installed apps of a category: id = command name (what the scripts run),
 * one entry per command, the plain one when there are variants */
static GtkWidget *app_combo(const AppKind *k, GList *all) {
    GtkWidget *c = gtk_combo_box_text_new();
    GPtrArray *a = g_ptr_array_new();
    for (GList *l = all; l; l = l->next) {
        const char *cats = g_desktop_app_info_get_categories(l->data);
        if (cats && strstr(cats, k->category) && g_app_info_get_executable(l->data))
            g_ptr_array_add(a, l->data);
    }
    g_ptr_array_sort(a, app_cmp);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint i = 0; i < a->len; i++) {             /* command -> entry */
        char *cmd = g_path_get_basename(g_app_info_get_executable(a->pdata[i]));
        GAppInfo *had = g_hash_table_lookup(seen, cmd);
        if (!had || (app_has_options(had) && !app_has_options(a->pdata[i])))
            g_hash_table_replace(seen, cmd, a->pdata[i]);
        else
            g_free(cmd);
    }
    for (guint i = 0; i < a->len; i++) {             /* in name order */
        char *cmd = g_path_get_basename(g_app_info_get_executable(a->pdata[i]));
        if (g_hash_table_lookup(seen, cmd) == a->pdata[i])
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), cmd,
                                      g_app_info_get_display_name(a->pdata[i]));
        g_free(cmd);
    }
    char *cur = apps_get(k->key);
    if (cur && *cur && !gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), cur)) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), cur, cur);   /* by hand */
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), cur);
    }
    g_free(cur);
    g_hash_table_destroy(seen);
    g_ptr_array_free(a, TRUE);
    g_signal_connect(c, "changed", G_CALLBACK(on_app_changed), (gpointer)k);
    return c;
}

static void page_apps(void) {
    GtkWidget *box;
    page_new("apps", _("Applications"), &box);
    GtkWidget *list = section(box, _("Default applications"));
    GList *all = g_app_info_get_all();
    for (size_t i = 0; i < G_N_ELEMENTS(app_kinds); i++)
        row(list, _(app_kinds[i].label), NULL, app_combo(&app_kinds[i], all));
    g_list_free_full(all, g_object_unref);
}

/* ---------- Mouse and keyboard ---------- */

/* Mouse and keyboard keys are lxsession's own (it applies them at login,
 * as lxinput writes them); the Cocon profile is a link to LXDE. The
 * touchpad (synaptics, no lxsession key) lives in desktop.conf and is
 * applied by `cocon-prefs --apply` at login. */

static char *lxs_user(void) {
    return g_build_filename(g_get_user_config_dir(), "lxsession", "LXDE", "desktop.conf", NULL);
}

static const Key K_M_ACC = { NULL, "/etc/xdg/lxsession/LXDE/desktop.conf", "Mouse", "AccFactor", 20 };
static const Key K_M_THR = { NULL, "/etc/xdg/lxsession/LXDE/desktop.conf", "Mouse", "AccThreshold", 10 };
static const Key K_M_LEFT = { NULL, "/etc/xdg/lxsession/LXDE/desktop.conf", "Mouse", "LeftHanded", 0 };
static const Key K_K_DELAY = { NULL, "/etc/xdg/lxsession/LXDE/desktop.conf", "Keyboard", "Delay", 500 };
static const Key K_K_INTERVAL = { NULL, "/etc/xdg/lxsession/LXDE/desktop.conf", "Keyboard", "Interval", 30 };
/* Beep has no switch: the X bell only rings through a PC speaker
 * (pcspkr), absent on most machines. The key is still applied. */
static const Key K_K_BEEP = { NULL, "/etc/xdg/lxsession/LXDE/desktop.conf", "Keyboard", "Beep", 1 };
/* def 2 = not set: see touch_tap() */
static const Key K_T_TAP = { "desktop.conf", NULL, "touchpad", "tap", 2 };
static const Key K_T_NATURAL = { "desktop.conf", NULL, "touchpad", "natural-scroll", 2 };

/* lxsession keys: name filled at run time (the user path) */
static Key lxk(const Key *k, char *path) {
    Key r = *k;
    r.name = path;
    return r;
}

static int lx_get(const Key *k) {
    char *p = lxs_user();
    Key r = lxk(k, p);
    int v = key_get(&r, FALSE);
    g_free(p);
    return v;
}

static void lx_set(const Key *k, int v) {
    char *p = lxs_user();
    Key r = lxk(k, p);
    key_set(&r, FALSE, v);
    g_free(p);
}

static void apply_pointer(Display *d) {
    int acc = CLAMP(lx_get(&K_M_ACC), 1, 100), thr = CLAMP(lx_get(&K_M_THR), 1, 100);
    XChangePointerControl(d, True, True, acc, 10, thr);
    unsigned char map[32];
    int n = XGetPointerMapping(d, map, sizeof map);
    if (n >= 3) {
        gboolean left = lx_get(&K_M_LEFT) != 0;
        map[0] = left ? 3 : 1;
        map[2] = left ? 1 : 3;
        XSetPointerMapping(d, map, n);
    }
}

static void apply_keyboard(Display *d) {
    int delay = CLAMP(lx_get(&K_K_DELAY), 100, 2000);
    int interval = CLAMP(lx_get(&K_K_INTERVAL), 5, 200);
    XkbSetAutoRepeatRate(d, XkbUseCoreKbd, delay, interval);
    XKeyboardControl kc;
    kc.bell_percent = lx_get(&K_K_BEEP) ? -1 : 0;
    XChangeKeyboardControl(d, KBBellPercent, &kc);
}

/* synclient value of a parameter, -1 if unknown */
static int syn_get(const char *name) {
    char *out = NULL;
    const char *argv[] = { "synclient", "-l", NULL };
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &out, NULL, NULL, NULL) || !out)
        return -1;
    int v = -1;
    char **lines = g_strsplit(out, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char *l = g_strstrip(lines[i]);
        size_t n = strlen(name);
        if (!strncmp(l, name, n) && (l[n] == ' ' || l[n] == '=')) {
            char *eq = strchr(l, '=');
            if (eq) v = atoi(eq + 1);
        }
    }
    g_strfreev(lines);
    g_free(out);
    return v;
}

static gboolean touchpad_present(void) {
    return have("synclient") && syn_get("TapButton1") >= 0;
}

/* the user's choice, else what the driver does now */
static gboolean touch_tap(void) {
    return key_get(&K_T_TAP, 2) == 2 ? syn_get("TapButton1") > 0 : key_get(&K_T_TAP, TRUE);
}

static gboolean touch_natural(void) {
    return key_get(&K_T_NATURAL, 2) == 2 ? syn_get("VertScrollDelta") < 0
                                         : key_get(&K_T_NATURAL, TRUE);
}

/* only once set here: an untouched touchpad keeps the Xorg setup */
static void apply_touchpad(void) {
    char *path = user_conf("desktop.conf");
    GKeyFile *kf = kf_open(path, NULL);
    gboolean set = g_key_file_has_group(kf, "touchpad");
    g_key_file_free(kf);
    g_free(path);
    if (!set || !touchpad_present()) return;
    gboolean tap = touch_tap(), nat = touch_natural();
    int v = abs(syn_get("VertScrollDelta")), h = abs(syn_get("HorizScrollDelta"));
    char *cmd = g_strdup_printf("synclient TapButton1=%d VertScrollDelta=%d HorizScrollDelta=%d",
                                tap ? 1 : 0, nat ? -v : v, nat ? -h : h);
    spawn(cmd);
    g_free(cmd);
}

static Display *xdpy(void) {
    GdkDisplay *d = gdk_display_get_default();
    return d && GDK_IS_X11_DISPLAY(d) ? gdk_x11_display_get_xdisplay(d) : NULL;
}

static void apply_input(void) {
    Display *d = xdpy();
    if (d) {
        apply_pointer(d);
        apply_keyboard(d);
        XFlush(d);
    }
    apply_touchpad();
}

/* scales: value shown as the user thinks of it, stored as lxsession's */
static void on_speed(GtkRange *r, gpointer u) {
    (void)u;
    if (g_syncing) return;
    lx_set(&K_M_ACC, (int)(gtk_range_get_value(r) * 10 + .5));
    Display *d = xdpy();
    if (d) { apply_pointer(d); XFlush(d); }
}

static void on_left(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps; (void)u;
    if (g_syncing) return;
    lx_set(&K_M_LEFT, gtk_switch_get_active(GTK_SWITCH(o)));
    Display *d = xdpy();
    if (d) { apply_pointer(d); XFlush(d); }
}

static void on_kb_scale(GtkRange *r, gpointer u) {
    if (g_syncing) return;
    int v = (int)(gtk_range_get_value(r) + .5);
    if (GPOINTER_TO_INT(u)) lx_set(&K_K_INTERVAL, 1000 / MAX(v, 1));  /* keys per second */
    else lx_set(&K_K_DELAY, v);
    Display *d = xdpy();
    if (d) { apply_keyboard(d); XFlush(d); }
}

static void on_touch(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps;
    if (g_syncing) return;
    key_set(u, TRUE, gtk_switch_get_active(GTK_SWITCH(o)));
    apply_touchpad();
}

/* "lo [-----o-----] hi": the words beside the slider, not GTK marks
 * (their labels hung under the trough ends, half outside the row) */
static GtkWidget *scale(double min, double max, double step, double val,
                        const char *lo, const char *hi, GCallback cb, gpointer u) {
    GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, min, max, step);
    gtk_scale_set_draw_value(GTK_SCALE(s), FALSE);
    gtk_range_set_value(GTK_RANGE(s), val);
    gtk_widget_set_size_request(s, 200, -1);
    g_signal_connect(s, "value-changed", cb, u);
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *l = gtk_label_new(lo), *r = gtk_label_new(hi);
    static GtkSizeGroup *lg, *rg;          /* sliders lined up */
    if (!lg) {
        lg = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
        rg = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    }
    gtk_size_group_add_widget(lg, l);
    gtk_size_group_add_widget(rg, r);
    gtk_label_set_xalign(GTK_LABEL(l), 1);
    gtk_label_set_xalign(GTK_LABEL(r), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "detail");
    gtk_style_context_add_class(gtk_widget_get_style_context(r), "detail");
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), s, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), r, FALSE, FALSE, 0);
    return h;
}

static void page_input(void) {
    GtkWidget *box, *list, *w;
    page_new("input", _("Mouse and keyboard"), &box);

    list = section(box, _("Mouse"));
    w = scale(1, 10, .5, lx_get(&K_M_ACC) / 10.0, _("Slow"), _("Fast"),
              G_CALLBACK(on_speed), NULL);
    row(list, _("Pointer speed"), NULL, w);
    w = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(w), lx_get(&K_M_LEFT) != 0);
    g_signal_connect(w, "notify::active", G_CALLBACK(on_left), NULL);
    row(list, _("Left-handed"), _("Swap the left and right buttons"), w);

    if (touchpad_present()) {
        list = section(box, _("Touchpad"));
        w = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(w), touch_tap());
        g_signal_connect(w, "notify::active", G_CALLBACK(on_touch), (gpointer)&K_T_TAP);
        row(list, _("Tap to click"), NULL, w);
        w = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(w), touch_natural());
        g_signal_connect(w, "notify::active", G_CALLBACK(on_touch), (gpointer)&K_T_NATURAL);
        row(list, _("Natural scrolling"), _("Content follows the fingers"), w);
    }

    list = section(box, _("Keyboard"));
    w = scale(150, 1000, 10, lx_get(&K_K_DELAY), _("Short"), _("Long"),
              G_CALLBACK(on_kb_scale), GINT_TO_POINTER(0));
    row(list, _("Repeat delay"), _("Before a held key repeats"), w);
    w = scale(5, 60, 1, 1000.0 / MAX(lx_get(&K_K_INTERVAL), 1), _("Slow"), _("Fast"),
              G_CALLBACK(on_kb_scale), GINT_TO_POINTER(1));
    row(list, _("Repeat speed"), NULL, w);
    GtkWidget *hint = gtk_label_new(_("The keyboard layout is a system setting: see trame."));
    gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(hint), "detail");
    gtk_box_pack_start(GTK_BOX(box), hint, FALSE, FALSE, 4);
}

/* ---------- Windows (Openbox) ---------- */

/* ~/.config/openbox/rc.xml, edited as text so comments and layout stay:
 * the value of the first <tag> inside the first <section>…</section>. A
 * missing user file starts as a copy of the system one. Then `openbox
 * --reconfigure`. rc.xml only gives the number of desktops at start: the
 * running window manager gets it through _NET_NUMBER_OF_DESKTOPS. */
#define RC_SYS "/etc/xdg/openbox/rc.xml"
#define CORNER_DEF 4

static char *rc_path(void) {
    return g_build_filename(g_get_user_config_dir(), "openbox", "rc.xml", NULL);
}

static char *rc_text(void) {
    char *p = rc_path(), *t = NULL;
    if (!g_file_get_contents(p, &t, NULL, NULL))
        g_file_get_contents(RC_SYS, &t, NULL, NULL);
    g_free(p);
    return t;
}

/* <tag> or <tag attr…> between s and e: the start of its value */
static char *xml_open(char *s, const char *e, const char *tag) {
    size_t n = strlen(tag);
    for (char *p = s; p && p < e && (p = strstr(p, "<")); p++)
        if (p < e && !strncmp(p + 1, tag, n) && (p[n + 1] == '>' || p[n + 1] == ' ')) {
            char *gt = strchr(p, '>');
            return gt && gt < e ? gt + 1 : NULL;
        }
    return NULL;
}

/* value bounds of <tag> in <sect>; *end NULL when the tag is missing,
 * *close = the "</sect>" (NULL when the section is missing) */
static char *rc_find(char *t, const char *sect, const char *tag, char **end, char **close) {
    char *c = g_strdup_printf("</%s>", sect), *tc = g_strdup_printf("</%s>", tag);
    char *s = xml_open(t, t + strlen(t), sect), *v = NULL;
    *end = *close = NULL;
    if (s && (*close = strstr(s, c)) && (v = xml_open(s, *close, tag)))
        *end = g_strstr_len(v, *close - v, tc);
    g_free(c);
    g_free(tc);
    return *end ? v : NULL;
}

static char *rc_get(const char *sect, const char *tag) {
    char *t = rc_text(), *end, *close, *v = NULL;
    char *a = t ? rc_find(t, sect, tag, &end, &close) : NULL;
    if (a) v = g_strstrip(g_strndup(a, end - a));
    g_free(t);
    return v;
}

static void rc_set(const char *sect, const char *tag, const char *val) {
    char *t = rc_text(), *end, *close;
    if (!t) return;
    char *a = rc_find(t, sect, tag, &end, &close), *out = NULL;
    if (a) {
        out = g_strdup_printf("%.*s%s%s", (int)(a - t), t, val, end);
    } else if (close) {                    /* a new line before </sect> */
        char *ls = close;
        while (ls > t && ls[-1] != '\n') ls--;
        out = g_strdup_printf("%.*s    <%s>%s</%s>\n%s", (int)(ls - t), t,
                              tag, val, tag, ls);
    } else {
        g_printerr("cocon-prefs: rc.xml has no <%s>\n", sect);
    }
    if (out) {
        char *p = rc_path();
        if (file_write(p, out)) spawn("openbox --reconfigure");
        g_free(p);
    }
    g_free(out);
    g_free(t);
}

static int rc_get_int(const char *sect, const char *tag, int def) {
    char *v = rc_get(sect, tag);
    int n = v && g_ascii_isdigit(*v) ? atoi(v) : def;
    g_free(v);
    return n;
}

static void rc_set_int(const char *sect, const char *tag, int n) {
    char v[16];
    g_snprintf(v, sizeof v, "%d", n);
    rc_set(sect, tag, v);
}

static int net_desktops(void) {
    Display *d = xdpy();
    if (!d) return 0;
    Atom type;
    int fmt, n = 0;
    unsigned long count, left;
    unsigned char *data = NULL;
    if (XGetWindowProperty(d, DefaultRootWindow(d),
            XInternAtom(d, "_NET_NUMBER_OF_DESKTOPS", False), 0, 1, False,
            XA_CARDINAL, &type, &fmt, &count, &left, &data) == Success
        && data && count == 1 && fmt == 32)
        n = (int)*(long *)data;
    if (data) XFree(data);
    return n;
}

static void net_desktops_set(int n) {
    Display *d = xdpy();
    if (!d) return;
    XEvent ev = { 0 };
    ev.xclient.type = ClientMessage;
    ev.xclient.window = DefaultRootWindow(d);
    ev.xclient.message_type = XInternAtom(d, "_NET_NUMBER_OF_DESKTOPS", False);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = n;
    XSendEvent(d, DefaultRootWindow(d), False,
               SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    XFlush(d);
}

static int g_corner_on = CORNER_DEF;    /* radius the switch turns back on */

static void on_corners(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps; (void)u;
    if (g_syncing) return;
    rc_set_int("theme", "cornerRadius",
               gtk_switch_get_active(GTK_SWITCH(o)) ? g_corner_on : 0);
}

static void on_desktops(GtkSpinButton *b, gpointer u) {
    (void)u;
    if (g_syncing) return;
    int n = gtk_spin_button_get_value_as_int(b);
    rc_set_int("desktops", "number", n);
    net_desktops_set(n);
}

static void on_follow(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps; (void)u;
    if (g_syncing) return;
    rc_set("focus", "followMouse", gtk_switch_get_active(GTK_SWITCH(o)) ? "yes" : "no");
}

/* The most used shortcuts, read-only: a fixed short list, each Openbox
 * one shown only when rc.xml still has it (`ctx` names a mouse context,
 * else the binding is searched anywhere). Super and Ctrl+Super belong to
 * cocon-dash and cocon-ctrl (XRecord, not rc.xml). Editing stays in
 * rc.xml. */
typedef struct {
    const char *need, *ctx, *keys, *what;
} Shortcut;

static const Shortcut shortcuts[] = {
    { "@cocon-dash", NULL, "Super", N_("Applications (Dash)") },
    { "@cocon-ctrl", NULL, "Ctrl+Super", N_("Quick settings") },
    { "key=\"A-Tab\"", NULL, "Alt+Tab", N_("Switch between windows") },
    { "key=\"A-F4\"", NULL, "Alt+F4", N_("Close the window") },
    { "key=\"W-d\"", NULL, "Super+D", N_("Show the desktop") },
    { "key=\"W-l\"", NULL, "Super+L", N_("Lock the screen") },
    { "key=\"Print\"", NULL, "Print", N_("Screenshot (with Alt: the window, Shift: an area)") },
    { "key=\"W-F1\"", NULL, "Super+F1…F4", N_("Go to desktop 1 to 4") },
    { "key=\"C-A-Left\"", NULL, "Ctrl+Alt+←/→", N_("Previous or next desktop") },
    { "button=\"Up\"", "Desktop", "Wheel", N_("On the desktop: previous or next desktop") },
    { "button=\"A-Up\"", "Frame", "Alt+Wheel", N_("On a window: previous or next desktop") },
};
/* key names that differ on French keyboards (Maj, Impr. écran…) */
static const char *key_names[] = { N_("Shift"), N_("Print"), N_("Wheel") };

static gboolean rc_has(const char *rc, const Shortcut *s) {
    if (s->need[0] == '@') return have(s->need + 1);
    if (!rc) return FALSE;
    if (!s->ctx) return strstr(rc, s->need) != NULL;
    char *open = g_strdup_printf("<context name=\"%s\">", s->ctx);
    const char *a = strstr(rc, open), *e = a ? strstr(a, "</context>") : NULL;
    g_free(open);
    return e && g_strstr_len(a, e - a, s->need) != NULL;
}

/* "Ctrl+Alt+←/→" as key caps */
static GtkWidget *key_caps(const char *keys) {
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    char **k = g_strsplit(keys, "+", -1);
    for (int i = 0; k[i]; i++) {
        if (i) gtk_box_pack_start(GTK_BOX(h), gtk_label_new("+"), FALSE, FALSE, 0);
        GtkWidget *l = gtk_label_new(_(k[i]));
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "keycap");
        gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
    }
    g_strfreev(k);
    return h;
}

static void page_shortcuts(void) {
    (void)key_names;
    GtkWidget *box;
    page_new("shortcuts", _("Shortcuts"), &box);
    char *rc = rc_text();
    GtkWidget *list = section(box, _("Most used"));
    for (guint i = 0; i < G_N_ELEMENTS(shortcuts); i++)
        if (rc_has(rc, &shortcuts[i]))
            row(list, _(shortcuts[i].what), NULL, key_caps(shortcuts[i].keys));
    g_free(rc);
    /* the one thing a new user cannot guess */
    GtkWidget *hint = gtk_label_new(_("Super is the key with the Windows logo, "
                                      "between Ctrl and Alt."));
    gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(hint), "detail");
    gtk_box_pack_start(GTK_BOX(box), hint, FALSE, FALSE, 4);
    /* more help: cocon-welcome has the handbook, the forum, bug reports */
    if (have("cocon-welcome")) {
        list = section(box, _("More help"));
        row(list, _("Welcome to SliTaz"), _("Where to start, handbook, forum, report a problem"),
            run_button(_("Open"), "cocon-welcome"));
    }
}

static void page_windows(void) {
    GtkWidget *box, *list, *w;
    page_new("windows", _("Windows"), &box);
    list = section(box, _("Windows"));
    int r = rc_get_int("theme", "cornerRadius", 0);
    if (r > 0) g_corner_on = r;
    w = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(w), r > 0);
    g_signal_connect(w, "notify::active", G_CALLBACK(on_corners), NULL);
    row(list, _("Rounded corners"), _("Maximized windows keep square corners"), w);
    char *fm = rc_get("focus", "followMouse");
    w = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(w), fm && !g_ascii_strcasecmp(fm, "yes"));
    g_free(fm);
    g_signal_connect(w, "notify::active", G_CALLBACK(on_follow), NULL);
    row(list, _("Focus follows the mouse"),
        _("A window gets the keyboard when the pointer enters it"), w);
    list = section(box, _("Desktops"));
    int n = net_desktops();
    if (n < 1) n = rc_get_int("desktops", "number", 2);
    w = gtk_spin_button_new_with_range(1, 8, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(w), n);
    g_signal_connect(w, "value-changed", G_CALLBACK(on_desktops), NULL);
    row(list, _("Number of desktops"), _("Shown as buttons in the panel"), w);
    if (have("obconf")) {
        list = section(box, _("More"));
        row(list, _("Openbox settings"), _("Window themes, title bar, margins…"),
            run_button(_("More options…"), "obconf"));
    }
}

/* ---------- Login (cocon-dm) ---------- */

/* /etc/cocon/dm.conf belongs to root. The page edits the automatic
 * login (no default-session row: whoever opens prefs has logged in
 * already, and the greeter then preselects the last session) and "Save" runs `cocon-su cocon-prefs --dm-set KEY=VALUE…`: one password
 * (doas or su) for the whole change, and as root prefs only takes those
 * keys with checked plain values. Run as root, prefs writes it at once. */
#define DM_CONF "/etc/cocon/dm.conf"

static const char *dm_keys[] = { "autologin-user", "autologin-session", NULL };
static GtkWidget *g_dm_combo[2], *g_dm_save, *g_dm_note;
static char *g_dm_cur[2];               /* combo ids matching the file */

static gboolean dm_value_ok(const char *k, const char *v) {
    if (strlen(v) > 64) return FALSE;
    for (const char *p = v; *p; p++)
        if (!g_ascii_isalnum(*p) && !strchr("._-/", *p)) return FALSE;
    if (!strcmp(k, "autologin-user") && *v) {
        struct passwd *pw = getpwnam(v);
        return pw && pw->pw_uid >= 1000;  /* never root */
    }
    return TRUE;
}

/* root side: cocon-prefs --dm-set KEY=VALUE… */
static int dm_set(int argc, char **argv) {
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, DM_CONF, G_KEY_FILE_KEEP_COMMENTS, NULL)) {
        g_printerr("cocon-prefs: cannot read %s\n", DM_CONF);
        return 1;
    }
    for (int i = 2; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        char *k = eq ? g_strndup(argv[i], eq - argv[i]) : NULL;
        if (!k || !list_has((char **)dm_keys, k) || !dm_value_ok(k, eq + 1)) {
            g_printerr("cocon-prefs: refused: %s\n", argv[i]);
            g_free(k);
            g_key_file_free(kf);
            return 2;
        }
        g_key_file_set_string(kf, "dm", k, eq + 1);
        g_free(k);
    }
    char *data = g_key_file_to_data(kf, NULL, NULL);
    int st = file_write(DM_CONF, data) ? 0 : 1;
    g_free(data);
    g_key_file_free(kf);
    return st;
}

/* select `v` like cocon-dm finds a session: the id, or a bare name in
 * any case ("cocon" = "x11/Cocon"); an unknown value is shown as is */
static void dm_select(GtkWidget *c, const char *v) {
    GtkTreeModel *m = gtk_combo_box_get_model(GTK_COMBO_BOX(c));
    int col = gtk_combo_box_get_id_column(GTK_COMBO_BOX(c));
    GtkTreeIter it;
    gboolean ok = gtk_tree_model_get_iter_first(m, &it);
    for (; ok; ok = gtk_tree_model_iter_next(m, &it)) {
        char *id;
        gtk_tree_model_get(m, &it, col, &id, -1);
        const char *bare = strchr(id, '/');
        gboolean hit = !strcmp(id, v) || (bare && *v && !g_ascii_strcasecmp(bare + 1, v));
        g_free(id);
        if (hit) {
            gtk_combo_box_set_active_iter(GTK_COMBO_BOX(c), &it);
            return;
        }
    }
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), v, v);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), v);
}

static void dm_changed(GtkComboBox *c, gpointer u) {
    (void)c; (void)u;
    if (g_syncing) return;
    gboolean diff = FALSE;
    const char *user = gtk_combo_box_get_active_id(GTK_COMBO_BOX(g_dm_combo[0]));
    gtk_widget_set_sensitive(g_dm_combo[1], user && *user);
    for (int i = 0; i < 2; i++) {
        const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(g_dm_combo[i]));
        diff |= g_strcmp0(id, g_dm_cur[i]) != 0;
    }
    gtk_widget_set_sensitive(g_dm_save, diff);
    gtk_label_set_text(GTK_LABEL(g_dm_note), "");
}

static void dm_load(void) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, DM_CONF, G_KEY_FILE_NONE, NULL);
    g_syncing = TRUE;
    for (int i = 0; i < 2; i++) {
        char *v = g_key_file_get_string(kf, "dm", dm_keys[i], NULL);
        dm_select(g_dm_combo[i], v ? g_strstrip(v) : "");
        g_free(v);
        g_free(g_dm_cur[i]);
        g_dm_cur[i] = g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(g_dm_combo[i])));
    }
    g_syncing = FALSE;
    g_key_file_free(kf);
    dm_changed(NULL, NULL);
}

static void dm_done(GPid pid, gint st, gpointer u) {
    (void)u;
    g_spawn_close_pid(pid);
    gboolean ok = g_spawn_check_exit_status(st, NULL);
    if (ok) dm_load();                    /* else the edits stay, to try again */
    else gtk_widget_set_sensitive(g_dm_save, TRUE);
    gtk_label_set_text(GTK_LABEL(g_dm_note), ok ? _("Saved") : _("Not saved"));
}

static void on_dm_save(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    GPtrArray *av = g_ptr_array_new_with_free_func(g_free);
    if (geteuid() != 0) g_ptr_array_add(av, g_strdup("cocon-su"));
    char *self = g_file_read_link("/proc/self/exe", NULL);
    g_ptr_array_add(av, self ? self : g_strdup("cocon-prefs"));
    g_ptr_array_add(av, g_strdup("--dm-set"));
    for (int i = 0; i < 2; i++) {
        const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(g_dm_combo[i]));
        if (g_strcmp0(id, g_dm_cur[i]))
            g_ptr_array_add(av, g_strdup_printf("%s=%s", dm_keys[i], id ? id : ""));
    }
    g_ptr_array_add(av, NULL);
    GPid pid;
    GError *e = NULL;
    if (g_spawn_async(NULL, (char **)av->pdata, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, &e)) {
        gtk_widget_set_sensitive(g_dm_save, FALSE);
        gtk_label_set_text(GTK_LABEL(g_dm_note), "");
        g_child_watch_add(pid, dm_done, NULL);
    } else {
        gtk_label_set_text(GTK_LABEL(g_dm_note), e->message);
        g_error_free(e);
    }
    g_ptr_array_free(av, TRUE);
}

/* the sessions the greeter lists: id "x11/<file>" or "wayland/<file>" */
static void dm_sessions(GtkWidget *c, const char *dir, const char *kind) {
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *f;
    GList *names = NULL;
    while (d && (f = g_dir_read_name(d)))
        if (g_str_has_suffix(f, ".desktop")) names = g_list_prepend(names, g_strdup(f));
    if (d) g_dir_close(d);
    names = g_list_sort(names, (GCompareFunc)g_ascii_strcasecmp);
    for (GList *l = names; l; l = l->next) {
        char *p = g_build_filename(dir, l->data, NULL);
        GKeyFile *kf = g_key_file_new();
        const char *G = G_KEY_FILE_DESKTOP_GROUP;
        if (g_key_file_load_from_file(kf, p, G_KEY_FILE_KEEP_TRANSLATIONS, NULL)
            && !kf_bool(kf, G, "Hidden", FALSE) && !kf_bool(kf, G, "NoDisplay", FALSE)) {
            char *base = g_strndup(l->data, strlen(l->data) - 8);
            char *id = g_strdup_printf("%s/%s", kind, base);
            char *name = g_key_file_get_locale_string(kf, G, "Name", NULL, NULL);
            char *label = !strcmp(kind, "wayland")
                ? g_strdup_printf("%s (Wayland)", name ? name : base)
                : g_strdup(name ? name : base);
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), id, label);
            g_free(label);
            g_free(name);
            g_free(id);
            g_free(base);
        }
        g_key_file_free(kf);
        g_free(p);
    }
    g_list_free_full(names, g_free);
}

static GtkWidget *dm_session_combo(const char *none) {
    GtkWidget *c = gtk_combo_box_text_new();
    if (none) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), "", none);
    dm_sessions(c, "/usr/share/xsessions", "x11");
    dm_sessions(c, "/usr/share/wayland-sessions", "wayland");
    return c;
}

static gboolean login_manager_is_dm(void) {
    char *t = NULL;
    gboolean on = g_file_get_contents("/etc/rcS.conf", &t, NULL, NULL)
                  && strstr(t, "\nLOGIN_MANAGER=\"cocon-dm\"");
    g_free(t);
    return on;
}

static void page_login(void) {
    GtkWidget *box, *list, *c;
    page_new("login", _("Login"), &box);
    list = section(box, _("Automatic login"));
    g_dm_combo[0] = c = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), "", _("Nobody"));
    struct passwd *pw;
    setpwent();
    while ((pw = getpwent()))
        if (pw->pw_uid >= 1000 && pw->pw_uid < 65534 && !strstr(pw->pw_shell, "nologin")
            && !g_str_has_suffix(pw->pw_shell, "false"))
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), pw->pw_name, pw->pw_name);
    endpwent();
    row(list, _("User"), _("Logged in without a password, once per boot"), c);
    g_dm_combo[1] = c = dm_session_combo(_("Last session used"));
    row(list, _("Session"), _("The desktop it opens: Cocon, LXDE, Openbox…"), c);

    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_top(h, 14);
    g_dm_save = gtk_button_new_with_label(_("Save"));
    if (geteuid() != 0) {
        gtk_button_set_image(GTK_BUTTON(g_dm_save),
            gtk_image_new_from_icon_name("dialog-password", GTK_ICON_SIZE_BUTTON));
        gtk_button_set_always_show_image(GTK_BUTTON(g_dm_save), TRUE);
        gtk_widget_set_tooltip_text(g_dm_save, _("Needs the administrator password"));
    }
    g_signal_connect(g_dm_save, "clicked", G_CALLBACK(on_dm_save), NULL);
    gtk_box_pack_end(GTK_BOX(h), g_dm_save, FALSE, FALSE, 0);
    g_dm_note = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_dm_note), 1);
    gtk_box_pack_end(GTK_BOX(h), g_dm_note, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
    if (!login_manager_is_dm()) {
        GtkWidget *l = gtk_label_new(_("The login manager is not cocon-dm: these settings "
            "apply once LOGIN_MANAGER=\"cocon-dm\" is set in /etc/rcS.conf."));
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "detail");
        gtk_widget_set_margin_top(l, 14);
        gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    }
    for (int i = 0; i < 2; i++)
        g_signal_connect(g_dm_combo[i], "changed", G_CALLBACK(dm_changed), NULL);
    dm_load();
}

/* ---------- Startup ---------- */

/* Autostart entries of the Cocon session, one switch each. Off: a user
 * copy with Hidden=true (spec: it hides the system entry). On: that copy
 * is removed when it only served to hide a system entry, or says
 * Hidden=false over a system entry shipped off. The desktop's
 * own parts are not listed: the dock has its own switch. */

static const char *core_entries[] = {
    "cocon-panel", "cocon-files-desktop", "cocon-ctrl-daemon", "cocon-dash-daemon",
    "cocon-dock-daemon", "cocon-prefs-apply", NULL
};

static char *auto_user(const char *base) {
    return g_build_filename(g_get_user_config_dir(), "autostart", base, NULL);
}

static void on_auto(GObject *o, GParamSpec *ps, gpointer u) {
    (void)ps;
    if (g_syncing) return;
    const char *src = u;                         /* entry shown: its file */
    char *base = g_path_get_basename(src), *user = auto_user(base);
    char *sys = g_build_filename("/etc/xdg/autostart", base, NULL);
    gboolean on = gtk_switch_get_active(GTK_SWITCH(o));
    GKeyFile *kf = kf_open(user, sys);
    /* a system entry shipped off (Hidden=true, as pli) needs a user
     * copy with Hidden=false to be on */
    GKeyFile *skf = kf_open(sys, NULL);
    gboolean sys_on = g_file_test(sys, G_FILE_TEST_EXISTS)
                      && !kf_bool(skf, "Desktop Entry", "Hidden", FALSE);
    g_key_file_free(skf);
    if (on && sys_on && kf_bool(kf, "Desktop Entry", "Hidden", FALSE)) {
        g_unlink(user);                          /* back to the system entry */
    } else {
        g_key_file_set_boolean(kf, "Desktop Entry", "Hidden", !on);
        kf_save(kf, user);
    }
    g_key_file_free(kf);
    g_free(sys);
    g_free(user);
    g_free(base);
}

/* Apps added here: a user entry marked X-Cocon-Prefs, removed by its
 * [-]; Exec without field codes (%U… mean nothing at login). */
#define AUTO_MARK "X-Cocon-Prefs"
static GtkWidget *g_auto_list, *g_auto_cands, *g_auto_search;
static void startup_refresh(void);

static void on_auto_add(GtkButton *b, gpointer u) {
    (void)u;
    const char *id = g_object_get_data(G_OBJECT(b), "fid");
    GDesktopAppInfo *a = g_desktop_app_info_new(id);
    if (!a) return;
    const char *exec = g_app_info_get_commandline(G_APP_INFO(a));
    GRegex *re = g_regex_new("\\s*%[a-zA-Z]", 0, 0, NULL);
    char *cmd = g_regex_replace_literal(re, exec ? exec : "", -1, 0, "", 0, NULL);
    g_regex_unref(re);
    GKeyFile *kf = g_key_file_new();
    const char *G = G_KEY_FILE_DESKTOP_GROUP;
    g_key_file_set_string(kf, G, "Type", "Application");
    g_key_file_set_string(kf, G, "Name", g_app_info_get_name(G_APP_INFO(a)));
    const char *c = g_app_info_get_description(G_APP_INFO(a));
    if (c) g_key_file_set_string(kf, G, "Comment", c);
    GIcon *gi = g_app_info_get_icon(G_APP_INFO(a));
    char *icon = gi ? g_icon_to_string(gi) : NULL;
    if (icon) g_key_file_set_string(kf, G, "Icon", icon);
    g_key_file_set_string(kf, G, "Exec", g_strstrip(cmd));
    g_key_file_set_string(kf, G, "OnlyShowIn", "Cocon;");
    g_key_file_set_boolean(kf, G, AUTO_MARK, TRUE);
    char *user = auto_user(id);
    kf_save(kf, user);
    g_free(user);
    g_free(icon);
    g_free(cmd);
    g_key_file_free(kf);
    g_object_unref(a);
    startup_refresh();
}

static void on_auto_remove(GtkButton *b, gpointer u) {
    (void)u;
    g_unlink(g_object_get_data(G_OBJECT(b), "fid"));   /* the user file */
    startup_refresh();
}

static void startup_refresh(void) {
    if (!g_auto_list) return;
    list_clear(g_auto_list);
    /* user entries override system ones of the same name */
    GHashTable *files = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char *udir = g_build_filename(g_get_user_config_dir(), "autostart", NULL);
    const char *dirs[] = { "/etc/xdg/autostart", udir };
    for (int i = 0; i < 2; i++) {
        GDir *d = g_dir_open(dirs[i], 0, NULL);
        const char *n;
        while (d && (n = g_dir_read_name(d)))
            if (g_str_has_suffix(n, ".desktop"))
                g_hash_table_replace(files, g_strdup(n), g_build_filename(dirs[i], n, NULL));
        if (d) g_dir_close(d);
    }
    g_free(udir);
    GList *names = g_list_sort(g_hash_table_get_keys(files), (GCompareFunc)strcmp);
    int shown = 0;
    g_syncing = TRUE;
    for (GList *l = names; l; l = l->next) {
        char *id = g_strndup(l->data, strlen(l->data) - 8);
        gboolean core = list_has((char **)core_entries, id);
        g_free(id);
        if (core) continue;
        const char *path = g_hash_table_lookup(files, l->data);
        GKeyFile *kf = g_key_file_new();
        if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_TRANSLATIONS, NULL)) {
            g_key_file_free(kf);
            continue;
        }
        const char *G = "Desktop Entry";
        char **only = g_key_file_get_string_list(kf, G, "OnlyShowIn", NULL, NULL);
        char **not = g_key_file_get_string_list(kf, G, "NotShowIn", NULL, NULL);
        char *tryexec = g_key_file_get_string(kf, G, "TryExec", NULL);
        gboolean in = (!only || list_has(only, "Cocon")) && !list_has(not, "Cocon");
        if (tryexec && !have(tryexec)) in = FALSE;
        char *name = g_key_file_get_locale_string(kf, G, "Name", NULL, NULL);
        char *comment = g_key_file_get_locale_string(kf, G, "Comment", NULL, NULL);
        if (in && name) {
            GtkWidget *ctl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            GtkWidget *s = gtk_switch_new();
            gtk_widget_set_valign(s, GTK_ALIGN_CENTER);
            gtk_switch_set_active(GTK_SWITCH(s), !kf_bool(kf, G, "Hidden", FALSE));
            g_signal_connect_data(s, "notify::active", G_CALLBACK(on_auto),
                                  g_strdup(path), (GClosureNotify)(void (*)(void))g_free, 0);
            gtk_box_pack_end(GTK_BOX(ctl), s, FALSE, FALSE, 0);  /* switches lined up */
            if (kf_bool(kf, G, AUTO_MARK, FALSE))
                gtk_box_pack_end(GTK_BOX(ctl), fav_button("list-remove-symbolic",
                    _("Remove from startup"), path, G_CALLBACK(on_auto_remove), NULL),
                    FALSE, FALSE, 0);
            row(g_auto_list, name, comment, ctl);
            shown++;
        }
        g_free(name);
        g_free(comment);
        g_free(tryexec);
        g_strfreev(only);
        g_strfreev(not);
        g_key_file_free(kf);
    }
    g_syncing = FALSE;
    if (!shown) row(g_auto_list, _("Nothing to start besides the desktop itself"), NULL, NULL);
    gtk_widget_show_all(g_auto_list);

    /* candidates: apps without an autostart entry of the same id */
    list_clear(g_auto_cands);
    char *q = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(g_auto_search)), -1);
    GList *all = g_list_sort(g_app_info_get_all(), name_cmp);
    for (GList *l = all; l; l = l->next) {
        GAppInfo *ai = l->data;
        if (!app_offered(ai, q) || g_hash_table_contains(files, g_app_info_get_id(ai)))
            continue;
        fav_row(g_auto_cands, G_DESKTOP_APP_INFO(ai), fav_button("list-add-symbolic",
            _("Start with the session"), g_app_info_get_id(ai), G_CALLBACK(on_auto_add), NULL));
    }
    g_list_free_full(all, g_object_unref);
    g_free(q);
    gtk_widget_show_all(g_auto_cands);
    g_list_free(names);
    g_hash_table_destroy(files);
}

static void page_startup(void) {
    GtkWidget *box;
    page_new("startup", _("Startup"), &box);
    g_auto_list = section(box, _("Started with the session"));
    g_auto_cands = app_picker(box, &g_auto_search, G_CALLBACK(startup_refresh));
    startup_refresh();
}

/* ---------- Memory ---------- */

/* What each running Cocon tool costs, in PSS: the memory shared between
 * processes (GTK and the other libraries) is split between them, so the
 * rows add up to what the desktop really takes. Only the user's own
 * cocon-* processes (their smaps_rollup needs no root) on this display,
 * prefs itself left out. Read every 2 s while the page is on screen. */

#define MEM_PAGE "memory"

static const struct { const char *cmd, *name; } mem_names[] = {
    { "cocon-files",   N_("Files and desktop") },
    { "cocon-panel",   N_("Panel") },
    { "cocon-dock",    N_("Dock") },
    { "cocon-ctrl",    N_("Quick settings") },
    { "cocon-dash",    N_("Applications") },
    { "cocon-mon",     N_("System Monitor") },
    { "cocon-player",  N_("Media Player") },
    { "cocon-shot",    N_("Screenshot") },
    { "cocon-welcome", N_("Welcome to SliTaz") },
};

typedef struct {
    char   *cmd;
    guint64 pss;     /* kB */
    int     n;       /* processes */
} MemUse;

static GtkWidget  *g_mem_list;
static GHashTable *g_mem_labels;    /* cmd -> value label, "" -> total */
static char       *g_mem_sig;       /* the tools listed, to rebuild on change */

/* "cocon-foo" from the command line, also for a script run by a shell */
static char *mem_tool(const char *pid) {
    char *path = g_strdup_printf("/proc/%s/cmdline", pid), *data = NULL, *tool = NULL;
    gsize len;
    if (g_file_get_contents(path, &data, &len, NULL) && len) {
        const char *a = data;
        char *b = g_path_get_basename(a);
        if (strlen(a) + 1 < len && (!strcmp(b, "sh") || !strcmp(b, "ash")
            || !strcmp(b, "bash") || !strcmp(b, "busybox"))) {
            g_free(b);
            b = g_path_get_basename(a + strlen(a) + 1);
        }
        if (g_str_has_prefix(b, "cocon-")) tool = b;
        else g_free(b);
    }
    g_free(data);
    g_free(path);
    return tool;
}

/* a process of this desktop: same display (a user may run two sessions) */
static gboolean mem_here(const char *pid) {
    const char *key = g_getenv("WAYLAND_DISPLAY") ? "WAYLAND_DISPLAY=" : "DISPLAY=";
    const char *mine = g_getenv(key[0] == 'W' ? "WAYLAND_DISPLAY" : "DISPLAY");
    char *path = g_strdup_printf("/proc/%s/environ", pid), *data = NULL;
    gsize len, kl = strlen(key);
    gboolean here = FALSE;
    if (mine && g_file_get_contents(path, &data, &len, NULL))
        for (gsize i = 0; i < len; i += strlen(data + i) + 1)
            if (!strncmp(data + i, key, kl)) {
                here = !strcmp(data + i + kl, mine);
                break;
            }
    g_free(data);
    g_free(path);
    return here;
}

static guint64 mem_pss(const char *pid) {
    char *path = g_strdup_printf("/proc/%s/smaps_rollup", pid), *data = NULL;
    guint64 kb = 0;
    if (g_file_get_contents(path, &data, NULL, NULL)) {
        char *p = strstr(data, "\nPss:");
        if (p) kb = g_ascii_strtoull(p + 5, NULL, 10);
    }
    g_free(data);
    g_free(path);
    return kb;
}

static void mem_free(gpointer u) {
    MemUse *m = u;
    g_free(m->cmd);
    g_free(m);
}

static gint mem_cmp(gconstpointer a, gconstpointer b) {
    const MemUse *x = *(MemUse **)a, *y = *(MemUse **)b;
    return x->pss < y->pss ? 1 : x->pss > y->pss ? -1 : strcmp(x->cmd, y->cmd);
}

/* the running tools, most costly first */
static GPtrArray *mem_scan(void) {
    GHashTable *by = g_hash_table_new(g_str_hash, g_str_equal);
    GPtrArray *a = g_ptr_array_new_with_free_func(mem_free);
    GDir *d = g_dir_open("/proc", 0, NULL);
    const char *pid;
    char self[16];
    g_snprintf(self, sizeof self, "%d", (int)getpid());
    while (d && (pid = g_dir_read_name(d))) {
        if (!g_ascii_isdigit(*pid) || !strcmp(pid, self)) continue;
        char *dir = g_build_filename("/proc", pid, NULL);
        GStatBuf st;
        gboolean mine = !g_stat(dir, &st) && st.st_uid == getuid();
        g_free(dir);
        char *tool = mine ? mem_tool(pid) : NULL;
        if (tool && !mem_here(pid)) g_clear_pointer(&tool, g_free);
        if (!tool) continue;
        guint64 kb = mem_pss(pid);
        MemUse *m = g_hash_table_lookup(by, tool);
        if (!m) {
            m = g_new0(MemUse, 1);
            m->cmd = tool;
            g_hash_table_insert(by, m->cmd, m);
            g_ptr_array_add(a, m);
        } else
            g_free(tool);
        m->pss += kb;
        m->n++;
    }
    if (d) g_dir_close(d);
    g_hash_table_destroy(by);
    g_ptr_array_sort(a, mem_cmp);
    return a;
}

static char *mem_mib(guint64 kb) {
    return g_strdup_printf(_("%.1f MiB"), kb / 1024.0);
}

static guint64 mem_total_kb(void) {
    char *data = NULL;
    guint64 kb = 0;
    if (g_file_get_contents("/proc/meminfo", &data, NULL, NULL)
        && g_str_has_prefix(data, "MemTotal:"))
        kb = g_ascii_strtoull(data + 9, NULL, 10);
    g_free(data);
    return kb;
}

static void mem_refresh(void) {
    GPtrArray *a = mem_scan();
    GString *sig = g_string_new(NULL);
    guint64 total = 0;
    for (guint i = 0; i < a->len; i++) {
        MemUse *m = a->pdata[i];
        g_string_append_printf(sig, "%s %d\n", m->cmd, m->n);
        total += m->pss;
    }
    /* same tools: values only, rows keep their place (no jumping list) */
    if (g_strcmp0(sig->str, g_mem_sig)) {
        g_free(g_mem_sig);
        g_mem_sig = g_string_free(sig, FALSE);
        list_clear(g_mem_list);
        g_hash_table_remove_all(g_mem_labels);
        for (guint i = 0; i < a->len; i++) {
            MemUse *m = a->pdata[i];
            const char *name = m->cmd;
            for (guint j = 0; j < G_N_ELEMENTS(mem_names); j++)
                if (!strcmp(mem_names[j].cmd, m->cmd)) name = _(mem_names[j].name);
            char *detail = m->n > 1
                ? g_strdup_printf(ngettext("%s, %d process", "%s, %d processes", m->n),
                                  m->cmd, m->n)
                : g_strdup(m->cmd);
            GtkWidget *l = gtk_label_new(NULL);
            row(g_mem_list, name, detail, l);
            g_hash_table_insert(g_mem_labels, g_strdup(m->cmd), l);
            g_free(detail);
        }
        if (!a->len)
            row(g_mem_list, _("No Cocon tool is running"), NULL, NULL);
        else {
            GtkWidget *l = gtk_label_new(NULL);
            row(g_mem_list, _("Total"), NULL, l);
            g_hash_table_insert(g_mem_labels, g_strdup(""), l);
        }
        gtk_widget_show_all(g_mem_list);
    } else
        g_string_free(sig, TRUE);
    for (guint i = 0; i < a->len; i++) {
        MemUse *m = a->pdata[i];
        GtkWidget *l = g_hash_table_lookup(g_mem_labels, m->cmd);
        char *v = mem_mib(m->pss);
        if (l) gtk_label_set_text(GTK_LABEL(l), v);
        g_free(v);
    }
    GtkWidget *l = g_hash_table_lookup(g_mem_labels, "");
    if (l) {
        guint64 ram = mem_total_kb();
        char *v = mem_mib(total);
        char *t = ram ? g_strdup_printf(_("%s, %.1f %% of the RAM"), v, total * 100.0 / ram)
                      : g_strdup(v);
        char *mk = g_markup_printf_escaped("<b>%s</b>", t);
        gtk_label_set_markup(GTK_LABEL(l), mk);
        g_free(mk);
        g_free(t);
        g_free(v);
    }
    g_ptr_array_unref(a);
}

static gboolean mem_tick(gpointer u) {
    (void)u;
    if (g_win && gtk_widget_get_mapped(g_win)
        && !g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(g_stack)), MEM_PAGE))
        mem_refresh();
    return G_SOURCE_CONTINUE;
}

static void on_page_changed(GObject *o, GParamSpec *ps, gpointer u) {
    (void)o; (void)ps; (void)u;
    mem_tick(NULL);
}

static void page_memory(void) {
    GtkWidget *box;
    page_new(MEM_PAGE, _("Memory"), &box);
    g_mem_labels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_mem_list = section(box, _("Cocon desktop"));
    GtkWidget *hint = gtk_label_new(_("Memory shared by several programs is split "
        "between them, so the total is what the Cocon desktop really uses. "
        "What you do not need can be turned off in Startup."));
    gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(hint), "detail");
    gtk_box_pack_start(GTK_BOX(box), hint, FALSE, FALSE, 4);
    g_signal_connect(g_stack, "notify::visible-child-name", G_CALLBACK(on_page_changed), NULL);
    g_timeout_add_seconds(2, mem_tick, NULL);
}

/* ---------- window ---------- */

static const char *CSS =
    ".section { font-weight: bold; margin-top: 18px; margin-bottom: 4px; }\n"
    ".detail { opacity: 0.65; font-size: 0.9em; }\n"
    "stacksidebar row { padding: 6px 14px; }\n"
    "stacksidebar separator { min-height: 0; background: none; }\n"
    ".keycap { padding: 2px 8px; border-radius: 5px; font-size: 0.9em;"
    " border: 1px solid alpha(currentColor, 0.3); background: alpha(currentColor, 0.06); }\n";

static void win_build(void) {
    GtkCssProvider *p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p, CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(p);

    g_win = gtk_application_window_new(g_app);
    gtk_window_set_title(GTK_WINDOW(g_win), _("Cocon Desktop Preferences"));
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "cocon-prefs");
    /* roomy, but never larger than the work area (1024x768 screens) */
    GdkRectangle wa = { 0, 0, 1366, 768 };
    GdkMonitor *mon = gdk_display_get_primary_monitor(gdk_display_get_default());
    if (!mon) mon = gdk_display_get_monitor(gdk_display_get_default(), 0);
    if (mon) gdk_monitor_get_workarea(mon, &wa);
    gtk_window_set_default_size(GTK_WINDOW(g_win), MIN(960, wa.width - 60),
                                MIN(700, wa.height - 90));
    gtk_window_set_position(GTK_WINDOW(g_win), GTK_WIN_POS_CENTER);
    g_stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(g_stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    GtkWidget *side = gtk_stack_sidebar_new();
    gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(side), GTK_STACK(g_stack));
    gtk_widget_set_size_request(side, 200, -1);
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(h), side, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), g_stack, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(g_win), h);

    page_appearance();
    if (have("cocon-panel")) page_panel();
    if (have("cocon-dock")) page_dock();
    page_apps();
    page_input();
    /* cocon-lock and its watcher are X11 only */
    if (xdpy() && have("cocon-lock")) page_lock();
    /* Openbox only: hidden under Wayland (tisse) */
    if (xdpy() && have("openbox")) page_windows();
    page_startup();
    page_memory();
    if (g_file_test(DM_CONF, G_FILE_TEST_EXISTS)) page_login();
    page_shortcuts();                     /* help, not a setting: last */
    gtk_widget_show_all(g_win);
}

static void show_page(const char *page) {
    if (!g_win) win_build();
    if (page && !gtk_stack_get_child_by_name(GTK_STACK(g_stack), page))
        g_printerr("cocon-prefs: no page '%s'\n", page);
    else if (page)
        gtk_stack_set_visible_child_name(GTK_STACK(g_stack), page);
    gtk_window_present(GTK_WINDOW(g_win));
}

static void on_activate(GApplication *app, gpointer u) {
    (void)app; (void)u;
    show_page(NULL);
}

static const char *USAGE =
    "Usage: cocon-prefs [PAGE]\n"
    "       cocon-prefs --apply   set mouse, keyboard and touchpad (login)\n"
    "Pages: appearance panel dock apps input lock windows startup memory login shortcuts\n";

static gint on_cmdline(GApplication *app, GApplicationCommandLine *cl, gpointer u) {
    (void)app; (void)u;
    int argc;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    const char *page = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h"))
            g_application_command_line_print(cl, "%s", USAGE);
        else if (argv[i][0] != '-')
            page = argv[i];
    }
    if (argc < 2 || page) show_page(page);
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

    /* root side of the Login page Save (through cocon-su): no GTK */
    if (argc > 1 && !strcmp(argv[1], "--dm-set"))
        return geteuid() == 0 ? dm_set(argc, argv) : 1;

    /* login: apply and leave, no instance, no window */
    if (argc > 1 && !strcmp(argv[1], "--apply")) {
        gdk_set_allowed_backends("x11");
        if (!gtk_init_check(&argc, &argv)) return 1;
        apply_input();
        return 0;
    }

    g_app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g_app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(g_app, "command-line", G_CALLBACK(on_cmdline), NULL);
    int st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    return st;
}
