/* cocon-edit — light text and code editor (GTK3).
 *
 * Milestone 1, the editor core (spec: ../README.md):
 *   - tabs, New / Open / Save / Save As / Close, recent files, drag and
 *     drop, FILE:LINE[:COL] on the command line, single instance;
 *   - our own undo / redo stack (GtkTextBuffer has none in GTK3), typing
 *     grouped by word, the saved point tracked so undo clears the '*';
 *   - find bar (incremental, case, regex), replace, go to line;
 *   - line numbers drawn in the left border window, current line
 *     highlight, auto-indent, tab / shift+tab on a block, spaces or tabs;
 *   - UTF-8, ISO-8859-1 fallback saved back as such, CRLF kept, atomic
 *     save (g_file_replace_contents keeps the mode);
 *   - a file we cannot write opens read only, "Edit as Root" through
 *     cocon-su.
 * Milestone 2, syntax colors from nanorc files (ours, then nano's):
 *   - POSIX ERE translated to GRegex, rules painted in order per line,
 *     multi-line regions tracked per line, recolored in idle slices;
 *   - syntax by file name or first line, or picked in the status bar;
 *     Ctrl+/ comments with the syntax `comment`, Tab gives `tabgives`.
 * Milestone 3, Markdown viewer:
 *   - a read-only view rebuilt from the source with tags (no HTML),
 *     code blocks colored by the syntax engine, tables, task boxes,
 *     links to other files and anchors, an outline pane; Ctrl+E.
 * Milestone 4, follow the file:
 *   - a file changed on disk reloads in place through a line diff (one
 *     undo step), changed lines amber; info bars when unsaved or gone.
 * Milestone 5, action plugins:
 *   - executables with a comment header in tools/ dirs, a Tools menu by
 *     syntax, an output panel with file:line links, Check / Format.
 *
 * Milestone 6: Preferences dialog, last session, fr.po, menu entry, icon.
 *
 * Settings: ~/.config/cocon/edit.conf ([edit] font, tab-width, spaces,
 * wrap, line-numbers, outline, markdown-view, session, width, height,
 * recent; [session] files, current).
 *
 * Usage: cocon-edit [-r] [-v] [FILE[:LINE[:COL]]]...
 *
 * Build: see src/Makefile. Runtime deps: gtk+3.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-edit"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#ifndef HELPDIR
#define HELPDIR "/usr/share/doc/cocon-edit"
#endif
#ifndef VERSION
#define VERSION "dev"
#endif

#define APP_ID       "org.slitaz.cocon.edit"
#define MAX_RECENT   12
#define MAX_UNDO     2000
#define MERGE_US     (2 * G_USEC_PER_SEC)   /* typing grouped within 2 s */
#define MAX_MARKS    10000                  /* search matches highlighted */
#define GUTTER_PAD   6

static gboolean dbg(void) {
    return g_getenv("COCON_EDIT_DEBUG") != NULL;
}

/* ---------- settings ---------- */

static gchar *g_conf;               /* ~/.config/cocon/edit.conf */
static gchar *s_font;               /* "Monospace 10" */
static int s_tabw = 4;
static gboolean s_spaces, s_wrap, s_lnum = TRUE;
static gboolean s_outline = TRUE, s_mdview = TRUE;   /* Markdown: outline, open in view */
static gboolean s_session;          /* no file given: reopen the last ones */
static int s_width = 820, s_height = 600;
static GPtrArray *s_recent;         /* paths, newest first */

static void conf_load(void) {
    GKeyFile *kf = g_key_file_new();
    s_recent = g_ptr_array_new_with_free_func(g_free);
    if (g_key_file_load_from_file(kf, g_conf, G_KEY_FILE_NONE, NULL)) {
        s_font = g_key_file_get_string(kf, "edit", "font", NULL);
        if (g_key_file_has_key(kf, "edit", "tab-width", NULL))
            s_tabw = CLAMP(g_key_file_get_integer(kf, "edit", "tab-width", NULL), 1, 16);
        s_spaces = g_key_file_get_boolean(kf, "edit", "spaces", NULL);
        s_wrap = g_key_file_get_boolean(kf, "edit", "wrap", NULL);
        if (g_key_file_has_key(kf, "edit", "line-numbers", NULL))
            s_lnum = g_key_file_get_boolean(kf, "edit", "line-numbers", NULL);
        if (g_key_file_has_key(kf, "edit", "outline", NULL))
            s_outline = g_key_file_get_boolean(kf, "edit", "outline", NULL);
        if (g_key_file_has_key(kf, "edit", "markdown-view", NULL))
            s_mdview = g_key_file_get_boolean(kf, "edit", "markdown-view", NULL);
        s_session = g_key_file_get_boolean(kf, "edit", "session", NULL);
        int w = g_key_file_get_integer(kf, "edit", "width", NULL);
        int h = g_key_file_get_integer(kf, "edit", "height", NULL);
        if (w > 200 && h > 150) { s_width = w; s_height = h; }
        gchar **r = g_key_file_get_string_list(kf, "edit", "recent", NULL, NULL);
        for (int i = 0; r && r[i] && i < MAX_RECENT; i++)
            g_ptr_array_add(s_recent, g_strdup(r[i]));
        g_strfreev(r);
    }
    if (!s_font || !*s_font) {
        g_free(s_font);
        s_font = g_strdup("Monospace 10");
    }
    g_key_file_free(kf);
}

static void conf_save(void) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, g_conf, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_string(kf, "edit", "font", s_font);
    g_key_file_set_integer(kf, "edit", "tab-width", s_tabw);
    g_key_file_set_boolean(kf, "edit", "spaces", s_spaces);
    g_key_file_set_boolean(kf, "edit", "wrap", s_wrap);
    g_key_file_set_boolean(kf, "edit", "line-numbers", s_lnum);
    g_key_file_set_boolean(kf, "edit", "outline", s_outline);
    g_key_file_set_boolean(kf, "edit", "markdown-view", s_mdview);
    g_key_file_set_boolean(kf, "edit", "session", s_session);
    g_key_file_set_integer(kf, "edit", "width", s_width);
    g_key_file_set_integer(kf, "edit", "height", s_height);
    g_key_file_set_string_list(kf, "edit", "recent",
        (const gchar * const *)s_recent->pdata, s_recent->len);
    gchar *dir = g_path_get_dirname(g_conf);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GError *e = NULL;
    if (!g_key_file_save_to_file(kf, g_conf, &e)) {
        g_printerr("cocon-edit: %s\n", e->message);
        g_error_free(e);
    }
    g_key_file_free(kf);
}

/* ---------- documents ---------- */

enum { OP_INS, OP_DEL };

typedef struct {
    int kind;           /* OP_INS / OP_DEL */
    int off;            /* char offset */
    GString *text;
} Op;

typedef struct {
    GPtrArray *ops;     /* Op*, in the order they happened */
    gint64 time;
    gboolean typing;    /* one char typed or deleted: may merge */
} Step;

/* A syntax from a nanorc file. Indexed at start (name, file regex,
 * headers), its color rules are read the first time a doc uses it. */
typedef struct {
    int style;          /* index in Syntax.styles */
    GRegex *re;         /* one-line rule */
    GRegex *start, *end;/* region rule, may span lines */
    int region;         /* bit of the line state for a region, -1 */
} Rule;

typedef struct {
    gchar *name, *path;
    int line;           /* the "syntax" line in path */
    GRegex *fname;
    GPtrArray *headers; /* GRegex*, matched on the first line */
    gchar *comment, *tabgives, *linter, *formatter;
    gboolean loaded;
    GArray *rules;      /* Rule, in file order: the last one paints over */
    GPtrArray *styles;  /* color specs ("bold,brightred,blue") */
    int nregions;
} Syntax;

typedef struct {
    GtkWidget *page;    /* vbox: info bar + scrolled view */
    GtkWidget *view;
    GtkTextBuffer *buf;
    GtkWidget *label;   /* tab label */
    GtkWidget *info;    /* current info bar, or NULL */
    GFile *file;        /* NULL = untitled */
    gchar *name;
    int untitled;       /* "Untitled N" */
    gboolean crlf, latin1, readonly, noperm;
    GPtrArray *undo, *redo;
    Step *pending;      /* open user action */
    int saved;          /* undo->len at the last save, -1 = lost */
    gboolean quiet;     /* loading or undoing: do not record */
    GtkTextTag *t_line, *t_search;
    int gutter_w;
    Syntax *syn;        /* NULL = plain text */
    GPtrArray *stags;   /* GtkTextTag* per syn->styles index */
    GArray *st;         /* guint64 per line: regions open at its start */
    int hl_from, hl_min;/* recolor from line hl_from, at least to hl_min */
    guint hl_idle;
    /* markdown: a view next to the source in a stack, an outline */
    GtkWidget *stack, *paned, *mview, *outline, *outline_sw;
    gboolean viewing, mhand;
    GArray *vheads;     /* VHead: headings of the view */
    GPtrArray *manon;   /* per-render tags: links, task boxes */
    GPtrArray *mhrs;    /* rule widgets, as wide as the view */
    GtkTextTag *mt_search;
    guint md_idle;
    int mwidth;
    /* follow the file: changes on disk reload the tab */
    gchar *mkeep_slug;  /* re-render: heading on top of the view, */
    int mkeep_dy;       /* and the pixels from it to the top */
    guint mkeep_id;
    GFileMonitor *mon;
    gchar *disk_sum;    /* md5 of the bytes last read or written */
    guint follow_id, chg_id;
    gint64 follow_t0;   /* first event of the burst waited for */
    gint64 follow_last; /* last look at the disk */
    gboolean follow_due;/* changed while not on screen: look when shown */
    gboolean gone, chg_wait;
    int info_kind;      /* INFO_* of the info bar shown */
    GtkTextTag *t_chg, *t_mark; /* changed lines: background, gutter */
} Doc;

enum { INFO_NONE, INFO_CHANGED, INFO_GONE };

static GtkApplication *g_app;
static GtkWidget *g_win, *g_nb, *g_hb;
static GtkWidget *g_pos, *g_goto_pop, *g_goto_entry;
static GtkWidget *g_st_msg, *g_st_tab, *g_st_enc, *g_st_eol, *g_st_ovr, *g_st_syn;
static GMenu *g_recent_menu;
static GtkCssProvider *g_font_css;
static gboolean g_readonly_arg, g_view_arg;
static gboolean g_help;            /* open_file() is opening the help */

static Doc *doc_of(GtkWidget *page) {
    return page ? g_object_get_data(G_OBJECT(page), "doc") : NULL;
}

static Doc *cur(void) {
    int n = gtk_notebook_get_current_page(GTK_NOTEBOOK(g_nb));
    return n < 0 ? NULL : doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), n));
}

static gboolean have_prog(const char *p) {
    gchar *x = g_find_program_in_path(p);
    gboolean r = x != NULL;
    g_free(x);
    return r;
}

static gboolean can_root(void) {
    return getuid() != 0 && have_prog("cocon-su");
}

/* "~/dir" for the title and the recent menu */
static gchar *pretty_dir(GFile *f) {
    GFile *p = g_file_get_parent(f);
    gchar *path = p ? g_file_get_path(p) : NULL;
    if (p) g_object_unref(p);
    if (!path) return g_file_get_uri(f);
    const char *home = g_get_home_dir();
    size_t n = strlen(home);
    if (!strncmp(path, home, n) && (path[n] == '/' || !path[n])) {
        gchar *s = g_strconcat("~", path + n, NULL);
        g_free(path);
        return s;
    }
    return path;
}

static void status_msg(const char *msg);

/* ---------- undo / redo ---------- */

static void op_free(gpointer p) {
    Op *o = p;
    g_string_free(o->text, TRUE);
    g_free(o);
}

static Step *step_new(void) {
    Step *s = g_new0(Step, 1);
    s->ops = g_ptr_array_new_with_free_func(op_free);
    return s;
}

static void step_free(gpointer p) {
    Step *s = p;
    if (!s) return;
    g_ptr_array_free(s->ops, TRUE);
    g_free(s);
}

static int op_len(Op *o) {
    return g_utf8_strlen(o->text->str, o->text->len);
}

/* A typed char (or a backspace / delete) joins the step on top when it
 * continues it: same kind, adjacent, quick, and not a new word. */
static gboolean step_merge(Doc *d, Step *s) {
    if (!s->typing || !d->undo->len || d->saved == (int)d->undo->len)
        return FALSE;
    Step *t = g_ptr_array_index(d->undo, d->undo->len - 1);
    if (!t->typing || s->time - t->time > MERGE_US)
        return FALSE;
    Op *a = g_ptr_array_index(t->ops, 0), *b = g_ptr_array_index(s->ops, 0);
    if (a->kind != b->kind)
        return FALSE;
    if (a->kind == OP_INS) {
        if (a->off + op_len(a) != b->off)
            return FALSE;
        gunichar last = g_utf8_get_char(g_utf8_prev_char(a->text->str + a->text->len));
        gunichar c = g_utf8_get_char(b->text->str);
        if (g_unichar_isspace(last) && !g_unichar_isspace(c))
            return FALSE;
        g_string_append(a->text, b->text->str);
    } else if (b->off + op_len(b) == a->off) {      /* backspace */
        g_string_prepend(a->text, b->text->str);
        a->off = b->off;
    } else if (b->off == a->off) {                   /* delete */
        g_string_append(a->text, b->text->str);
    } else
        return FALSE;
    t->time = s->time;
    return TRUE;
}

static void step_close(Doc *d) {
    Step *s = d->pending;
    d->pending = NULL;
    if (!s) return;
    if (!s->ops->len) { step_free(s); return; }
    g_ptr_array_set_size(d->redo, 0);
    if (d->saved > (int)d->undo->len)
        d->saved = -1;
    s->time = g_get_monotonic_time();
    if (s->ops->len == 1) {
        Op *o = g_ptr_array_index(s->ops, 0);
        s->typing = op_len(o) == 1 && o->text->str[0] != '\n';
    }
    if (step_merge(d, s)) {
        step_free(s);
        return;
    }
    g_ptr_array_add(d->undo, s);
    if (d->undo->len > MAX_UNDO) {
        g_ptr_array_remove_index(d->undo, 0);
        d->saved = d->saved > 0 ? d->saved - 1 : -1;
    }
}

static void record(Doc *d, int kind, int off, const char *text, int len) {
    if (d->quiet) return;
    gboolean alone = d->pending == NULL;    /* change outside a user action */
    if (alone) d->pending = step_new();
    Op *o = g_new0(Op, 1);
    o->kind = kind;
    o->off = off;
    o->text = g_string_new_len(text, len);
    g_ptr_array_add(d->pending->ops, o);
    if (alone) step_close(d);
}

static void on_insert_text(GtkTextBuffer *b, GtkTextIter *at, gchar *text, gint len, Doc *d) {
    (void)b;
    record(d, OP_INS, gtk_text_iter_get_offset(at), text, len);
}

static void on_delete_range(GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e, Doc *d) {
    if (d->quiet) return;
    gchar *t = gtk_text_buffer_get_slice(b, s, e, TRUE);
    record(d, OP_DEL, gtk_text_iter_get_offset(s), t, strlen(t));
    g_free(t);
}

static void on_begin_ua(GtkTextBuffer *b, Doc *d) {
    (void)b;
    if (!d->quiet && !d->pending) d->pending = step_new();
}

static void on_end_ua(GtkTextBuffer *b, Doc *d) {
    (void)b;
    step_close(d);
}

static void sync_modified(Doc *d) {
    gtk_text_buffer_set_modified(d->buf, (int)d->undo->len != d->saved);
}

static void undo_redo(Doc *d, gboolean redo) {
    GPtrArray *from = redo ? d->redo : d->undo, *to = redo ? d->undo : d->redo;
    if (!d || d->pending || !from->len || d->readonly) return;
    /* steal the last step (no g_ptr_array_steal_index before glib 2.58) */
    Step *s = g_ptr_array_index(from, from->len - 1);
    from->pdata[from->len - 1] = NULL;
    g_ptr_array_set_size(from, from->len - 1);
    d->quiet = TRUE;
    GtkTextIter a, b;
    /* the changed-on-disk marks would point at the wrong lines now */
    gtk_text_buffer_get_bounds(d->buf, &a, &b);
    gtk_text_buffer_remove_tag(d->buf, d->t_chg, &a, &b);
    gtk_text_buffer_remove_tag(d->buf, d->t_mark, &a, &b);
    int n = s->ops->len;
    for (int k = 0; k < n; k++) {
        Op *o = g_ptr_array_index(s->ops, redo ? k : n - 1 - k);
        gboolean del = (o->kind == OP_INS) != redo;  /* undo an insert = delete */
        gtk_text_buffer_get_iter_at_offset(d->buf, &a, o->off);
        if (del) {
            gtk_text_buffer_get_iter_at_offset(d->buf, &b, o->off + op_len(o));
            gtk_text_buffer_delete(d->buf, &a, &b);
        } else {
            gtk_text_buffer_insert(d->buf, &a, o->text->str, o->text->len);
        }
        gtk_text_buffer_place_cursor(d->buf, &a);
    }
    d->quiet = FALSE;
    g_ptr_array_add(to, s);
    sync_modified(d);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(d->view),
        gtk_text_buffer_get_insert(d->buf));
}

static void undo_reset(Doc *d) {
    g_ptr_array_set_size(d->undo, 0);
    g_ptr_array_set_size(d->redo, 0);
    d->saved = 0;
}

/* ---------- titles and status ---------- */

static void title_update(void) {
    Doc *d = cur();
    if (!d) return;
    gchar *t = g_strdup_printf("%s%s", gtk_text_buffer_get_modified(d->buf) ? "*" : "", d->name);
    gtk_header_bar_set_title(GTK_HEADER_BAR(g_hb), t);
    gchar *dir = d->file ? pretty_dir(d->file) : NULL;
    gchar *sub;
    if (d->readonly)
        sub = g_strdup_printf("%s — %s", dir ? dir : "", _("Read only"));
    else if (d->file && !g_file_query_exists(d->file, NULL))
        sub = g_strdup_printf("%s — %s", dir ? dir : "", _("New file"));
    else
        sub = g_strdup(dir ? dir : "");
    gtk_header_bar_set_subtitle(GTK_HEADER_BAR(g_hb), sub);
    gchar *wt = g_strdup_printf("%s - %s", t, _("Cocon Edit"));
    gtk_window_set_title(GTK_WINDOW(g_win), wt);
    g_free(wt);
    g_free(sub);
    g_free(dir);
    g_free(t);
}

static void label_update(Doc *d) {
    gchar *t = g_strdup_printf("%s%s", gtk_text_buffer_get_modified(d->buf) ? "*" : "", d->name);
    gtk_label_set_text(GTK_LABEL(d->label), t);
    g_free(t);
    gchar *tip = d->file ? g_file_get_parse_name(d->file) : NULL;
    gtk_widget_set_tooltip_text(gtk_widget_get_parent(d->label), tip);
    g_free(tip);
}

static void status_update(void) {
    Doc *d = cur();
    if (!d) return;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(d->buf, &it, gtk_text_buffer_get_insert(d->buf));
    gchar *p = g_strdup_printf(_("Ln %d, Col %d"),
        gtk_text_iter_get_line(&it) + 1, gtk_text_iter_get_line_offset(&it) + 1);
    gtk_button_set_label(GTK_BUTTON(g_pos), p);
    g_free(p);
    /* the cursor position means nothing while reading the view */
    gtk_widget_set_visible(g_pos, !d->viewing);
    gchar *t = g_strdup_printf(s_spaces ? _("Spaces: %d") : _("Tab width: %d"), s_tabw);
    gtk_label_set_text(GTK_LABEL(g_st_tab), t);
    g_free(t);
    gtk_label_set_text(GTK_LABEL(g_st_enc), d->latin1 ? "ISO-8859-1" : "UTF-8");
    gtk_label_set_text(GTK_LABEL(g_st_eol), d->crlf ? "CRLF" : "LF");
    gtk_label_set_text(GTK_LABEL(g_st_ovr),
        gtk_text_view_get_overwrite(GTK_TEXT_VIEW(d->view)) ? _("OVR") : _("INS"));
}

static guint g_msg_id;

static gboolean msg_clear(gpointer u) {
    (void)u;
    gtk_label_set_text(GTK_LABEL(g_st_msg), "");
    g_msg_id = 0;
    return G_SOURCE_REMOVE;
}

static void status_msg(const char *msg) {
    gtk_label_set_text(GTK_LABEL(g_st_msg), msg);
    if (g_msg_id) g_source_remove(g_msg_id);
    g_msg_id = g_timeout_add_seconds(4, msg_clear, NULL);
}

static void error_dialog(const char *what, const char *detail) {
    GtkWidget *dl = gtk_message_dialog_new(GTK_WINDOW(g_win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", what);
    if (detail)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dl), "%s", detail);
    gtk_dialog_run(GTK_DIALOG(dl));
    gtk_widget_destroy(dl);
}

/* ---------- recent files ---------- */

static void recent_menu_fill(void) {
    g_menu_remove_all(g_recent_menu);
    int n = 0;
    for (guint i = 0; i < s_recent->len; i++) {
        const char *path = g_ptr_array_index(s_recent, i);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) continue;
        GFile *f = g_file_new_for_path(path);
        gchar *base = g_file_get_basename(f), *dir = pretty_dir(f);
        gchar *label = g_strdup_printf("%s — %s", base, dir);
        /* '_' would be a mnemonic in a menu label */
        gchar **parts = g_strsplit(label, "_", -1);
        gchar *safe = g_strjoinv("__", parts);
        GMenuItem *mi = g_menu_item_new(safe, NULL);
        g_menu_item_set_action_and_target(mi, "win.open-recent", "s", path);
        g_menu_append_item(g_recent_menu, mi);
        g_object_unref(mi);
        g_strfreev(parts);
        g_free(safe); g_free(label); g_free(base); g_free(dir);
        g_object_unref(f);
        n++;
    }
    if (!n) {
        GMenuItem *mi = g_menu_item_new(_("No recent file"), "win.none");
        g_menu_append_item(g_recent_menu, mi);
        g_object_unref(mi);
    }
}

static void recent_add(GFile *f) {
    gchar *path = g_file_get_path(f);
    if (!path) return;
    for (guint i = 0; i < s_recent->len; i++)
        if (!strcmp(g_ptr_array_index(s_recent, i), path)) {
            g_ptr_array_remove_index(s_recent, i);
            break;
        }
    g_ptr_array_insert(s_recent, 0, path);
    if (s_recent->len > MAX_RECENT)
        g_ptr_array_set_size(s_recent, MAX_RECENT);
    recent_menu_fill();
    conf_save();
}

/* ---------- view: gutter, current line, tabs ---------- */

static int char_width(GtkWidget *w, const char *s) {
    PangoLayout *l = gtk_widget_create_pango_layout(w, s);
    int pw;
    pango_layout_get_pixel_size(l, &pw, NULL);
    g_object_unref(l);
    return pw;
}

/* the changed-on-disk color: amber, readable on light and dark */
#define CHG_R 0.95
#define CHG_G 0.70
#define CHG_B 0.05

static void gutter_update(Doc *d) {
    int w = 0;
    if (s_lnum) {
        int lines = gtk_text_buffer_get_line_count(d->buf), digits = 1;
        while (lines >= 10) { lines /= 10; digits++; }
        if (digits < 2) digits = 2;
        w = digits * char_width(d->view, "0") + 2 * GUTTER_PAD;
    }
    if (w != d->gutter_w) {
        d->gutter_w = w;
        gtk_text_view_set_border_window_size(GTK_TEXT_VIEW(d->view), GTK_TEXT_WINDOW_LEFT, w);
    }
}

static void tabs_update(Doc *d) {
    PangoTabArray *t = pango_tab_array_new(1, TRUE);
    pango_tab_array_set_tab(t, 0, PANGO_TAB_LEFT, s_tabw * char_width(d->view, " "));
    gtk_text_view_set_tabs(GTK_TEXT_VIEW(d->view), t);
    pango_tab_array_free(t);
}

static void stags_recolor(Doc *d);

static void on_style_updated(GtkWidget *w, Doc *d) {
    (void)w;
    GtkStyleContext *sc = gtk_widget_get_style_context(d->view);
    GdkRGBA fg;
    gtk_style_context_get_color(sc, gtk_style_context_get_state(sc), &fg);
    fg.alpha = 0.07;
    g_object_set(d->t_line, "paragraph-background-rgba", &fg, NULL);
    tabs_update(d);
    d->gutter_w = -1;
    gutter_update(d);
    stags_recolor(d);
}

static gboolean on_view_draw(GtkWidget *w, cairo_t *cr, Doc *d) {
    GtkTextView *tv = GTK_TEXT_VIEW(w);
    GdkWindow *win = gtk_text_view_get_window(tv, GTK_TEXT_WINDOW_LEFT);
    if (!s_lnum || !win || !gtk_cairo_should_draw_window(cr, win))
        return FALSE;
    cairo_save(cr);
    gtk_cairo_transform_to_window(cr, w, win);
    int ww = gdk_window_get_width(win), wh = gdk_window_get_height(win);

    GtkStyleContext *sc = gtk_widget_get_style_context(w);
    GdkRGBA fg;
    gtk_style_context_get_color(sc, gtk_style_context_get_state(sc), &fg);

    GtkTextIter it, ins;
    gtk_text_buffer_get_iter_at_mark(d->buf, &ins, gtk_text_buffer_get_insert(d->buf));
    int cur_line = gtk_text_iter_get_line(&ins);
    int bx, by;
    gtk_text_view_window_to_buffer_coords(tv, GTK_TEXT_WINDOW_LEFT, 0, 0, &bx, &by);
    gtk_text_view_get_line_at_y(tv, &it, by, NULL);

    PangoLayout *lay = gtk_widget_create_pango_layout(w, NULL);
    for (;;) {
        int y, h, wy;
        gtk_text_view_get_line_yrange(tv, &it, &y, &h);
        gtk_text_view_buffer_to_window_coords(tv, GTK_TEXT_WINDOW_LEFT, 0, y, NULL, &wy);
        if (wy > wh) break;
        int line = gtk_text_iter_get_line(&it);
        char num[16];
        g_snprintf(num, sizeof num, "%d", line + 1);
        pango_layout_set_text(lay, num, -1);
        int tw;
        pango_layout_get_pixel_size(lay, &tw, NULL);
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, line == cur_line ? 0.9 : 0.4);
        cairo_move_to(cr, ww - tw - GUTTER_PAD, wy);
        pango_cairo_show_layout(cr, lay);
        if (gtk_text_iter_has_tag(&it, d->t_mark)) {    /* changed on disk */
            cairo_set_source_rgba(cr, CHG_R, CHG_G, CHG_B, 1);
            cairo_rectangle(cr, 0, wy, 3, h);
            cairo_fill(cr);
        }
        if (!gtk_text_iter_forward_line(&it)) break;
    }
    g_object_unref(lay);
    cairo_restore(cr);
    return FALSE;
}

static void current_line_update(Doc *d) {
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gtk_text_buffer_remove_tag(d->buf, d->t_line, &s, &e);
    if (gtk_text_buffer_get_has_selection(d->buf)) return;
    gtk_text_buffer_get_iter_at_mark(d->buf, &s, gtk_text_buffer_get_insert(d->buf));
    gtk_text_iter_set_line_offset(&s, 0);
    e = s;
    gtk_text_iter_forward_line(&e);
    gtk_text_buffer_apply_tag(d->buf, d->t_line, &s, &e);
}

/* ---------- find bar ---------- */

/* Find works on what is shown: the source, or the Markdown view */
static GtkTextView *fview(Doc *d) {
    return GTK_TEXT_VIEW(d->viewing ? d->mview : d->view);
}

static GtkTextBuffer *fbuf(Doc *d) {
    return gtk_text_view_get_buffer(fview(d));
}

static GtkTextTag *ftag(Doc *d) {
    return d->viewing ? d->mt_search : d->t_search;
}

typedef struct { int s, e, bs, be; } Match;   /* char and byte offsets */

static GtkWidget *f_rev, *f_entry, *f_repl_box, *f_repl, *f_case, *f_regex, *f_count;
static GArray *f_matches;
static Doc *f_doc;          /* the doc f_matches belongs to */
static gboolean f_dirty = TRUE;
static GRegex *f_re;
static gchar *f_text;       /* buffer text matching f_matches */
static int f_origin;        /* where incremental search starts */
static guint f_idle;

static void find_clear_marks(Doc *d) {
    if (!d) return;
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gtk_text_buffer_remove_tag(d->buf, d->t_search, &s, &e);
    if (d->mview) {
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->mview));
        gtk_text_buffer_get_bounds(b, &s, &e);
        gtk_text_buffer_remove_tag(b, d->mt_search, &s, &e);
    }
}

static void find_entry_error(gboolean err) {
    GtkStyleContext *sc = gtk_widget_get_style_context(f_entry);
    if (err) gtk_style_context_add_class(sc, "error");
    else gtk_style_context_remove_class(sc, "error");
}

/* All the matches of the find entry in the current doc, highlighted */
static void find_compute(void) {
    Doc *d = cur();
    if (f_doc && f_doc != d) find_clear_marks(f_doc);
    f_doc = d;
    f_dirty = FALSE;
    g_array_set_size(f_matches, 0);
    if (f_re) { g_regex_unref(f_re); f_re = NULL; }
    g_free(f_text);
    f_text = NULL;
    find_entry_error(FALSE);
    gtk_label_set_text(GTK_LABEL(f_count), "");
    if (!d) return;
    find_clear_marks(d);
    const char *pat = gtk_entry_get_text(GTK_ENTRY(f_entry));
    if (!*pat) return;

    gboolean rx = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f_regex));
    GRegexCompileFlags fl = G_REGEX_MULTILINE;
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f_case)))
        fl |= G_REGEX_CASELESS;
    gchar *p = rx ? g_strdup(pat) : g_regex_escape_string(pat, -1);
    GError *err = NULL;
    f_re = g_regex_new(p, fl, 0, &err);
    g_free(p);
    if (!f_re) {
        find_entry_error(TRUE);
        gtk_label_set_text(GTK_LABEL(f_count), _("Invalid pattern"));
        g_error_free(err);
        return;
    }
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(fbuf(d), &s, &e);
    f_text = gtk_text_buffer_get_slice(fbuf(d), &s, &e, TRUE);
    GMatchInfo *mi;
    int lastb = 0, lastc = 0;
    g_regex_match(f_re, f_text, 0, &mi);
    while (g_match_info_matches(mi)) {
        int bs, be;
        g_match_info_fetch_pos(mi, 0, &bs, &be);
        if (be > bs) {
            Match m = { 0, 0, bs, be };
            m.s = lastc + g_utf8_strlen(f_text + lastb, bs - lastb);
            m.e = m.s + g_utf8_strlen(f_text + bs, be - bs);
            lastb = be;
            lastc = m.e;
            g_array_append_val(f_matches, m);
        }
        g_match_info_next(mi, NULL);
    }
    g_match_info_free(mi);
    for (guint i = 0; i < f_matches->len && i < MAX_MARKS; i++) {
        Match *m = &g_array_index(f_matches, Match, i);
        gtk_text_buffer_get_iter_at_offset(fbuf(d), &s, m->s);
        gtk_text_buffer_get_iter_at_offset(fbuf(d), &e, m->e);
        gtk_text_buffer_apply_tag(fbuf(d), ftag(d), &s, &e);
    }
    if (!f_matches->len) {
        find_entry_error(TRUE);
        gtk_label_set_text(GTK_LABEL(f_count), _("No match"));
    }
}

/* Index of the match that is exactly the selection, or -1 */
static int find_selected(Doc *d) {
    GtkTextIter s, e;
    if (!gtk_text_buffer_get_selection_bounds(fbuf(d), &s, &e)) return -1;
    int so = gtk_text_iter_get_offset(&s), eo = gtk_text_iter_get_offset(&e);
    for (guint i = 0; i < f_matches->len; i++) {
        Match *m = &g_array_index(f_matches, Match, i);
        if (m->s == so && m->e == eo) return i;
        if (m->s > so) break;
    }
    return -1;
}

static void find_count_update(Doc *d) {
    if (!f_matches->len) return;
    int i = find_selected(d);
    gchar *t = i >= 0
        ? g_strdup_printf(_("%d of %u"), i + 1, f_matches->len)
        : g_strdup_printf(ngettext("%u match", "%u matches", f_matches->len), f_matches->len);
    gtk_label_set_text(GTK_LABEL(f_count), t);
    g_free(t);
}

static void find_select(Doc *d, int i) {
    Match *m = &g_array_index(f_matches, Match, i);
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(fbuf(d), &s, m->s);
    gtk_text_buffer_get_iter_at_offset(fbuf(d), &e, m->e);
    gtk_text_buffer_select_range(fbuf(d), &s, &e);
    gtk_text_view_scroll_to_mark(fview(d),
        gtk_text_buffer_get_insert(fbuf(d)), 0.2, FALSE, 0, 0);
    find_count_update(d);
}

/* Next (dir > 0) or previous match from the selection, or the first one
 * at or after `from` when from >= 0. Wraps around. */
static void find_go(int dir, int from) {
    Doc *d = cur();
    if (!d) return;
    if (f_dirty || f_doc != d) find_compute();
    if (!f_matches->len) return;
    GtkTextIter s, e;
    gtk_text_buffer_get_selection_bounds(fbuf(d), &s, &e);
    int so = gtk_text_iter_get_offset(&s), eo = gtk_text_iter_get_offset(&e);
    int n = f_matches->len, pick = -1;
    if (from >= 0 || dir > 0) {
        int at = from >= 0 ? from : eo;
        for (int i = 0; i < n && pick < 0; i++)
            if (g_array_index(f_matches, Match, i).s >= at) pick = i;
        if (pick < 0) pick = 0;
    } else {
        for (int i = n - 1; i >= 0 && pick < 0; i--)
            if (g_array_index(f_matches, Match, i).e <= so) pick = i;
        if (pick < 0) pick = n - 1;
    }
    find_select(d, pick);
}

static void on_find_changed(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    f_dirty = TRUE;
    find_go(1, f_origin);
}

static void on_find_toggled(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    f_dirty = TRUE;
    find_go(1, f_origin);
}

static void find_hide(void) {
    gtk_revealer_set_reveal_child(GTK_REVEALER(f_rev), FALSE);
    find_clear_marks(f_doc);
    f_doc = NULL;
    f_dirty = TRUE;
    Doc *d = cur();
    if (d) gtk_widget_grab_focus(GTK_WIDGET(fview(d)));
}

static void find_show(gboolean replace) {
    Doc *d = cur();
    if (!d) return;
    GtkTextIter s, e;
    gboolean sel = gtk_text_buffer_get_selection_bounds(fbuf(d), &s, &e);
    f_origin = gtk_text_iter_get_offset(&s);
    if (sel && gtk_text_iter_get_line(&s) == gtk_text_iter_get_line(&e)) {
        gchar *t = gtk_text_buffer_get_text(fbuf(d), &s, &e, FALSE);
        g_signal_handlers_block_by_func(f_entry, on_find_changed, NULL);
        gtk_entry_set_text(GTK_ENTRY(f_entry), t);
        g_signal_handlers_unblock_by_func(f_entry, on_find_changed, NULL);
        g_free(t);
    }
    gtk_widget_set_visible(f_repl_box, replace && !d->readonly && !d->viewing);
    gtk_revealer_set_reveal_child(GTK_REVEALER(f_rev), TRUE);
    gtk_widget_grab_focus(f_entry);
    f_dirty = TRUE;
    find_compute();
    find_count_update(d);
}

static gboolean find_refresh_idle(gpointer u) {
    (void)u;
    f_idle = 0;
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(f_rev)) && f_dirty) {
        find_compute();
        Doc *d = cur();
        if (d) find_count_update(d);
    }
    return G_SOURCE_REMOVE;
}

/* The replacement of match i (references expanded in regex mode) */
static gchar *find_expand(int i) {
    const char *r = gtk_entry_get_text(GTK_ENTRY(f_repl));
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(f_regex)))
        return g_strdup(r);
    Match *m = &g_array_index(f_matches, Match, i);
    GMatchInfo *mi;
    gchar *out = NULL;
    if (g_regex_match_full(f_re, f_text, -1, m->bs, 0, &mi, NULL))
        out = g_match_info_expand_references(mi, r, NULL);
    g_match_info_free(mi);
    return out ? out : g_strdup(r);
}

static void replace_range(Doc *d, int s, int e, const char *with) {
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_offset(fbuf(d), &a, s);
    gtk_text_buffer_get_iter_at_offset(fbuf(d), &b, e);
    gtk_text_buffer_delete(fbuf(d), &a, &b);
    gtk_text_buffer_insert(fbuf(d), &a, with, -1);
}

static void on_replace(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    Doc *d = cur();
    if (!d || d->readonly || d->viewing) return;
    if (f_dirty || f_doc != d) find_compute();
    int i = find_selected(d);
    if (i >= 0) {
        Match m = g_array_index(f_matches, Match, i);
        gchar *with = find_expand(i);
        gtk_text_buffer_begin_user_action(fbuf(d));
        replace_range(d, m.s, m.e, with);
        gtk_text_buffer_end_user_action(fbuf(d));
        g_free(with);
        find_compute();
    }
    find_go(1, -1);
}

static void on_replace_all(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    Doc *d = cur();
    if (!d || d->readonly || d->viewing) return;
    find_compute();
    int n = f_matches->len;
    if (!n) return;
    gchar **with = g_new0(gchar *, n);
    for (int i = 0; i < n; i++)
        with[i] = find_expand(i);
    gtk_text_buffer_begin_user_action(fbuf(d));
    for (int i = n - 1; i >= 0; i--) {
        Match *m = &g_array_index(f_matches, Match, i);
        replace_range(d, m->s, m->e, with[i]);
    }
    gtk_text_buffer_end_user_action(fbuf(d));
    for (int i = 0; i < n; i++) g_free(with[i]);
    g_free(with);
    find_compute();
    gchar *t = g_strdup_printf(ngettext("%d replaced", "%d replaced", n), n);
    gtk_label_set_text(GTK_LABEL(f_count), t);
    g_free(t);
}

static gboolean on_find_key(GtkWidget *w, GdkEventKey *ev, gpointer u) {
    (void)w; (void)u;
    if (ev->keyval == GDK_KEY_Escape) {
        find_hide();
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) {
        find_go(ev->state & GDK_SHIFT_MASK ? -1 : 1, -1);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Tab && gtk_widget_get_visible(f_repl_box)) {
        gtk_widget_grab_focus(f_repl);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_repl_key(GtkWidget *w, GdkEventKey *ev, gpointer u) {
    (void)w; (void)u;
    if (ev->keyval == GDK_KEY_Escape) {
        find_hide();
        return TRUE;
    }
    return FALSE;
}

/* ---------- syntax: nanorc files ----------
 *
 * Search order, first syntax of a name wins: ~/.config/cocon/edit/syntax,
 * our package dir, then nano's own files when nano is installed.
 * Rules are POSIX ERE (GNU flavor) translated to PCRE for GRegex. Each
 * line is painted rule after rule into a byte array of style indexes,
 * the last rule wins (nano semantics), then applied as runs of tags. */

#ifndef PKGDATADIR
#define PKGDATADIR "/usr/share/cocon-edit"
#endif
#define MAX_LINE_HL  20000      /* longer lines (minified) stay plain */
#define HL_SLICE_US  8000       /* idle work per run */

static GPtrArray *g_syntaxes;   /* Syntax*, in search order */

/* POSIX ERE -> PCRE: \< \> \` \' and backslashes inside [...] */
static gchar *ere_to_pcre(const char *s) {
    GString *o = g_string_new(NULL);
    for (const char *p = s; *p; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case '<': g_string_append(o, "\\b(?=\\w)"); break;
            case '>': g_string_append(o, "\\b(?<=\\w)"); break;
            case '`': g_string_append(o, "\\A"); break;
            case '\'': g_string_append(o, "\\z"); break;
            default: g_string_append_c(o, '\\'); g_string_append_c(o, *p);
            }
            continue;
        }
        if (*p != '[') {
            g_string_append_c(o, *p);
            continue;
        }
        g_string_append_c(o, *p++);
        if (*p == '^') g_string_append_c(o, *p++);
        if (*p == ']') { g_string_append(o, "\\]"); p++; }
        for (; *p && *p != ']'; p++) {
            if (*p == '[' && (p[1] == ':' || p[1] == '=' || p[1] == '.')) {
                const char *e = p + 2;
                while (*e && !(e[0] == p[1] && e[1] == ']')) e++;
                if (*e) {
                    g_string_append_len(o, p, e + 2 - p);
                    p = e + 1;
                    continue;
                }
            }
            if (*p == '\\') g_string_append(o, "\\\\");
            else if (*p == '[') g_string_append(o, "\\[");
            else g_string_append_c(o, *p);
        }
        if (!*p) break;
        g_string_append_c(o, ']');
    }
    return g_string_free(o, FALSE);
}

static GRegex *rx_new(const char *ere, gboolean icase, const char *where) {
    gchar *pat = ere_to_pcre(ere);
    GError *e = NULL;
    GRegex *r = g_regex_new(pat, G_REGEX_OPTIMIZE | (icase ? G_REGEX_CASELESS : 0), 0, &e);
    if (!r) {
        if (dbg()) g_printerr("cocon-edit: %s: \"%s\": %s\n", where, ere, e->message);
        g_error_free(e);
    }
    g_free(pat);
    return r;
}

static void skip_blank(char **p) {
    while (**p == ' ' || **p == '\t') (*p)++;
}

/* A nanorc argument: "quoted" (ends at a quote followed by a blank or the
 * end of the line, so inner quotes need no escape) or a bare word. */
static gchar *take_arg(char **pp) {
    char *p = *pp;
    skip_blank(&p);
    if (*p != '"') {
        char *e = p;
        while (*e && *e != ' ' && *e != '\t') e++;
        *pp = e;
        return e > p ? g_strndup(p, e - p) : NULL;
    }
    p++;
    for (char *q = p; *q; q++)
        if (*q == '"' && (!q[1] || q[1] == ' ' || q[1] == '\t')) {
            *pp = q + 1;
            return g_strndup(p, q - p);
        }
    *pp = p + strlen(p);
    return NULL;
}

static Syntax *syn_find(const char *name) {
    for (guint i = 0; g_syntaxes && i < g_syntaxes->len; i++) {
        Syntax *s = g_ptr_array_index(g_syntaxes, i);
        if (!strcmp(s->name, name)) return s;
    }
    return NULL;
}

/* Index the syntaxes of one nanorc file: name, file regex, headers */
static void syn_index_file(const char *path) {
    gchar *data;
    if (!g_file_get_contents(path, &data, NULL, NULL)) return;
    gchar **l = g_strsplit(data, "\n", -1);
    Syntax *cur_s = NULL;
    for (int i = 0; l[i]; i++) {
        char *p = l[i];
        skip_blank(&p);
        if (!strncmp(p, "syntax", 6) && (p[6] == ' ' || p[6] == '\t')) {
            p += 6;
            gchar *name = take_arg(&p);
            cur_s = NULL;
            if (!name || !strcmp(name, "default") || !strcmp(name, "none")
                || !strcmp(name, "nanohelp") || syn_find(name)) {
                g_free(name);
                continue;
            }
            cur_s = g_new0(Syntax, 1);
            cur_s->name = name;
            cur_s->path = g_strdup(path);
            cur_s->line = i;
            cur_s->headers = g_ptr_array_new_with_free_func((GDestroyNotify)g_regex_unref);
            GString *alt = g_string_new(NULL);
            gchar *a;
            while ((a = take_arg(&p))) {
                g_string_append_printf(alt, "%s(%s)", alt->len ? "|" : "", a);
                g_free(a);
            }
            if (alt->len) cur_s->fname = rx_new(alt->str, FALSE, name);
            g_string_free(alt, TRUE);
            g_ptr_array_add(g_syntaxes, cur_s);
        } else if (cur_s && !strncmp(p, "header", 6) && (p[6] == ' ' || p[6] == '\t')) {
            p += 6;
            gchar *a;
            while ((a = take_arg(&p))) {
                GRegex *r = rx_new(a, FALSE, cur_s->name);
                if (r) g_ptr_array_add(cur_s->headers, r);
                g_free(a);
            }
        }
    }
    g_strfreev(l);
    g_free(data);
}

static gint cmp_str(gconstpointer a, gconstpointer b) {
    return strcmp(*(char **)a, *(char **)b);
}

static void syn_index_dir(const char *dir) {
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return;
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
    const char *n;
    while ((n = g_dir_read_name(d)))
        if (g_str_has_suffix(n, ".nanorc"))
            g_ptr_array_add(files, g_build_filename(dir, n, NULL));
    g_dir_close(d);
    g_ptr_array_sort(files, cmp_str);
    for (guint i = 0; i < files->len; i++)
        syn_index_file(g_ptr_array_index(files, i));
    g_ptr_array_free(files, TRUE);
}

/* Our data dir sub (syntax, tools): installed, COCON_EDIT_DATADIR, or
 * when run from the repo edit/src/cocon-edit -> edit/data */
static gchar *data_dir(const char *sub) {
    const char *dd = g_getenv("COCON_EDIT_DATADIR");
    gchar *ours = g_build_filename(dd && *dd ? dd : PKGDATADIR, sub, NULL);
    if (g_file_test(ours, G_FILE_TEST_IS_DIR)) return ours;
    gchar *exe = g_file_read_link("/proc/self/exe", NULL);
    if (exe) {
        gchar *dir = g_path_get_dirname(exe);
        gchar *repo = g_build_filename(dir, "..", "data", sub, NULL);
        if (g_file_test(repo, G_FILE_TEST_IS_DIR)) {
            g_free(ours);
            ours = repo;
        } else
            g_free(repo);
        g_free(dir);
        g_free(exe);
    }
    return ours;
}

static void syn_index(void) {
    g_syntaxes = g_ptr_array_new();
    gchar *user = g_build_filename(g_get_user_config_dir(), "cocon", "edit", "syntax", NULL);
    gchar *ours = data_dir("syntax");
    syn_index_dir(user);
    syn_index_dir(ours);
    syn_index_dir("/usr/share/nano");
    syn_index_dir("/usr/share/nano/extra");
    if (dbg()) g_printerr("cocon-edit: %u syntaxes (%s, %s, nano)\n", g_syntaxes->len, user, ours);
    g_free(user);
    g_free(ours);
}

static int syn_style(Syntax *s, const char *spec) {
    for (guint i = 0; i < s->styles->len; i++)
        if (!strcmp(g_ptr_array_index(s->styles, i), spec)) return i;
    g_ptr_array_add(s->styles, g_strdup(spec));
    return s->styles->len - 1;
}

/* Read the rules of s from its file, once */
static void syn_load(Syntax *s) {
    if (s->loaded) return;
    s->loaded = TRUE;
    s->rules = g_array_new(FALSE, TRUE, sizeof(Rule));
    s->styles = g_ptr_array_new_with_free_func(g_free);
    gchar *data;
    if (!g_file_get_contents(s->path, &data, NULL, NULL)) return;
    gchar **l = g_strsplit(data, "\n", -1);
    for (int i = s->line + 1; l[i]; i++) {
        char *p = l[i];
        skip_blank(&p);
        if (!*p || *p == '#') continue;
        char *kw = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        int kl = p - kw;
        if (kl == 6 && !strncmp(kw, "syntax", 6)) break;
        gboolean ic = kl == 6 && !strncmp(kw, "icolor", 6);
        if (ic || (kl == 5 && !strncmp(kw, "color", 5))) {
            gchar *spec = take_arg(&p);
            if (!spec) continue;
            int style = syn_style(s, spec);
            g_free(spec);
            for (;;) {
                skip_blank(&p);
                if (!*p) break;
                Rule r = { style, NULL, NULL, NULL, -1 };
                if (!strncmp(p, "start=", 6)) {
                    p += 6;
                    gchar *a = take_arg(&p);
                    skip_blank(&p);
                    gchar *b = NULL;
                    if (!strncmp(p, "end=", 4)) { p += 4; b = take_arg(&p); }
                    if (a && b && s->nregions < 64) {
                        r.start = rx_new(a, ic, s->name);
                        r.end = rx_new(b, ic, s->name);
                        if (r.start && r.end) {
                            r.region = s->nregions++;
                            g_array_append_val(s->rules, r);
                        }
                    }
                    g_free(a);
                    g_free(b);
                } else {
                    gchar *a = take_arg(&p);
                    if (!a) break;
                    r.re = rx_new(a, ic, s->name);
                    if (r.re) g_array_append_val(s->rules, r);
                    g_free(a);
                }
            }
        } else if (kl == 7 && !strncmp(kw, "comment", 7)) {
            g_free(s->comment);
            s->comment = take_arg(&p);
        } else if (kl == 8 && !strncmp(kw, "tabgives", 8)) {
            g_free(s->tabgives);
            s->tabgives = take_arg(&p);
        } else if ((kl == 6 && !strncmp(kw, "linter", 6)) || (kl == 9 && !strncmp(kw, "formatter", 9))) {
            gchar **dst = kl == 6 ? &s->linter : &s->formatter;
            g_free(*dst);
            *dst = g_strstrip(g_strdup(p));
        }
    }
    g_strfreev(l);
    g_free(data);
    if (dbg())
        g_printerr("cocon-edit: syntax %s: %u rules, %u styles, %d regions (%s)\n", s->name,
            s->rules->len, s->styles->len, s->nregions, s->path);
}

/* The syntax of a file: by name first, then by its first line */
static Syntax *syn_detect(GFile *f, const char *first) {
    gchar *path = f ? g_file_get_path(f) : NULL;
    Syntax *found = NULL;
    for (guint i = 0; path && !found && i < g_syntaxes->len; i++) {
        Syntax *s = g_ptr_array_index(g_syntaxes, i);
        if (s->fname && g_regex_match(s->fname, path, 0, NULL)) found = s;
    }
    for (guint i = 0; first && !found && i < g_syntaxes->len; i++) {
        Syntax *s = g_ptr_array_index(g_syntaxes, i);
        for (guint k = 0; k < s->headers->len && !found; k++)
            if (g_regex_match(g_ptr_array_index(s->headers, k), first, 0, NULL)) found = s;
    }
    g_free(path);
    return found;
}

/* ---- colors: nano names mapped to a palette for dark and light themes */

static const struct { const char *name, *dark, *light; } pal[] = {
    { "white", "#d7dae0", "#3c3c3c" },       { "black", "#7f848e", "#1e1e1e" },
    { "red", "#e06c75", "#b3261e" },         { "green", "#98c379", "#2e7d32" },
    { "yellow", "#e5c07b", "#8a6100" },      { "blue", "#61afef", "#1d5fbf" },
    { "magenta", "#c678dd", "#8e24aa" },     { "cyan", "#56b6c2", "#00797f" },
    { "brightwhite", "#ffffff", "#000000" }, { "brightblack", "#8b929e", "#6b6b6b" },
    { "brightred", "#ff7b86", "#d32f2f" },   { "brightgreen", "#b5e890", "#388e3c" },
    { "brightyellow", "#f0d58a", "#a86f00" },{ "brightblue", "#8cc8ff", "#1565c0" },
    { "brightmagenta", "#e19bf5", "#ad1fa8" },{ "brightcyan", "#7fdbe6", "#00838f" },
    { "grey", "#7f848e", "#7a7a7a" },        { "gray", "#7f848e", "#7a7a7a" },
    { "pink", "#ffafd7", "#c2185b" },        { "purple", "#af87ff", "#6a1b9a" },
    { "mauve", "#d7afff", "#7b1fa2" },       { "lagoon", "#5fafd7", "#0277bd" },
    { "mint", "#87d7af", "#00796b" },        { "lime", "#afd75f", "#558b2f" },
    { "peach", "#ffaf87", "#d84315" },       { "orange", "#ffaf00", "#e65100" },
    { "latte", "#d7af87", "#8d6e63" },       { "rosy", "#d787af", "#ad1457" },
    { "beet", "#af5f87", "#880e4f" },        { "plum", "#af5faf", "#6a1b9a" },
    { "sea", "#5f87d7", "#1565c0" },         { "sky", "#87afff", "#1976d2" },
    { "slate", "#87afd7", "#455a64" },       { "teal", "#5fafaf", "#00695c" },
    { "sage", "#afd7af", "#558b2f" },        { "brown", "#af875f", "#6d4c41" },
    { "ocher", "#d7af5f", "#9e7700" },       { "sand", "#d7d7af", "#827717" },
    { "tawny", "#d7875f", "#bf360c" },       { "brick", "#d75f5f", "#b71c1c" },
    { "crimson", "#ff4d4d", "#c62828" },
};

static gboolean color_lookup(const char *name, gboolean dark, GdkRGBA *c) {
    if (!name || !*name || !strcmp(name, "normal")) return FALSE;
    if (name[0] == '#') {
        if (strlen(name) == 4) {    /* #rgb */
            char h[8] = { '#', name[1], name[1], name[2], name[2], name[3], name[3], 0 };
            return gdk_rgba_parse(c, h);
        }
        return gdk_rgba_parse(c, name);
    }
    char buf[32];
    if (!strncmp(name, "light", 5)) {    /* nano 5: lightred = bright, no bold */
        g_snprintf(buf, sizeof buf, "bright%s", name + 5);
        name = buf;
    }
    for (guint i = 0; i < G_N_ELEMENTS(pal); i++)
        if (!strcmp(pal[i].name, name))
            return gdk_rgba_parse(c, dark ? pal[i].dark : pal[i].light);
    return FALSE;
}

static gboolean view_is_dark(GtkWidget *v) {
    GtkStyleContext *sc = gtk_widget_get_style_context(v);
    GdkRGBA fg;
    gtk_style_context_get_color(sc, gtk_style_context_get_state(sc), &fg);
    return 0.299 * fg.red + 0.587 * fg.green + 0.114 * fg.blue > 0.5;
}

/* "[bold,][italic,]fg[,bg]" onto a tag */
static void style_apply(GtkTextTag *t, const char *spec, gboolean dark) {
    gchar **parts = g_strsplit(spec, ",", -1);
    int i = 0;
    gboolean bold = FALSE, italic = FALSE;
    for (; parts[i]; i++) {
        if (!strcmp(parts[i], "bold")) bold = TRUE;
        else if (!strcmp(parts[i], "italic")) italic = TRUE;
        else break;
    }
    GdkRGBA c;
    if (parts[i] && color_lookup(parts[i], dark, &c))
        g_object_set(t, "foreground-rgba", &c, NULL);
    else
        g_object_set(t, "foreground-set", FALSE, NULL);
    if (parts[i] && parts[i + 1] && color_lookup(parts[i + 1], dark, &c)) {
        c.alpha = 0.35;
        g_object_set(t, "background-rgba", &c, NULL);
    } else
        g_object_set(t, "background-set", FALSE, NULL);
    g_object_set(t, "weight", bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL,
                 "style", italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL, NULL);
    g_strfreev(parts);
}

/* Syntax tags are named "syn:<spec>": recolor every one of a buffer */
static void syn_tag_recolor(GtkTextTag *t, gpointer dark) {
    gchar *name = NULL;
    g_object_get(t, "name", &name, NULL);
    if (name && g_str_has_prefix(name, "syn:"))
        style_apply(t, name + 4, GPOINTER_TO_INT(dark));
    g_free(name);
}

static void buffer_recolor(GtkTextBuffer *b, gboolean dark) {
    gtk_text_tag_table_foreach(gtk_text_buffer_get_tag_table(b), syn_tag_recolor,
        GINT_TO_POINTER(dark));
}

static void stags_recolor(Doc *d) {
    buffer_recolor(d->buf, view_is_dark(d->view));
}

/* The tag of each style of s in buffer b (created and colored once) */
static void syn_tags(Syntax *s, GtkTextBuffer *b, gboolean dark, GPtrArray *out) {
    GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(b);
    g_ptr_array_set_size(out, 0);
    for (guint i = 0; i < s->styles->len; i++) {
        const char *spec = g_ptr_array_index(s->styles, i);
        gchar *nm = g_strdup_printf("syn:%s", spec);
        GtkTextTag *t = gtk_text_tag_table_lookup(tt, nm);
        if (!t) {
            t = gtk_text_buffer_create_tag(b, nm, NULL);
            style_apply(t, spec, dark);
        }
        g_ptr_array_add(out, t);
        g_free(nm);
    }
}

/* ---- painting */

static void stags_remove(Doc *d, GtkTextIter *s, GtkTextIter *e) {
    for (guint i = 0; i < d->stags->len; i++)
        gtk_text_buffer_remove_tag(d->buf, g_ptr_array_index(d->stags, i), s, e);
}

static void paint(short *attr, int from, int to, int style) {
    for (int i = from; i < to; i++) attr[i] = style;
}

/* Paint one line of text with the rules of syn into attr (a style index
 * per byte, -1 = none). `in` = regions open at the start; returns the
 * regions still open at the end. */
static guint64 syn_paint(Syntax *syn, const char *txt, int len, guint64 in, short *attr) {
    paint(attr, 0, len, -1);
    guint64 open = in;
    GArray *rules = syn->rules;
    for (guint k = 0; k < rules->len; k++) {
        Rule *r = &g_array_index(rules, Rule, k);
        GMatchInfo *mi;
        int ms, me;
        if (r->re) {
            g_regex_match_full(r->re, txt, len, 0, G_REGEX_MATCH_NOTEMPTY, &mi, NULL);
            while (g_match_info_matches(mi)) {
                g_match_info_fetch_pos(mi, 0, &ms, &me);
                paint(attr, ms, me, r->style);
                g_match_info_next(mi, NULL);
            }
            g_match_info_free(mi);
            continue;
        }
        guint64 bit = (guint64)1 << r->region;
        int pos = 0;
        if (open & bit) {
            if (!g_regex_match_full(r->end, txt, len, 0, 0, &mi, NULL)) {
                g_match_info_free(mi);
                paint(attr, 0, len, r->style);
                continue;
            }
            g_match_info_fetch_pos(mi, 0, &ms, &me);
            g_match_info_free(mi);
            paint(attr, 0, me, r->style);
            open &= ~bit;
            pos = me;
        }
        while (pos <= len) {
            if (!g_regex_match_full(r->start, txt, len, pos, G_REGEX_MATCH_NOTEMPTY, &mi, NULL)) {
                g_match_info_free(mi);
                break;
            }
            g_match_info_fetch_pos(mi, 0, &ms, &me);
            g_match_info_free(mi);
            int es, ee;
            if (g_regex_match_full(r->end, txt, len, me, 0, &mi, NULL)) {
                g_match_info_fetch_pos(mi, 0, &es, &ee);
                g_match_info_free(mi);
                paint(attr, ms, ee, r->style);
                pos = ee > ms ? ee : ms + 1;
            } else {
                g_match_info_free(mi);
                paint(attr, ms, len, r->style);
                open |= bit;
                break;
            }
        }
    }
    return open;
}

/* attr runs -> tags[style] on b, the text starting at char offset off */
static void runs_apply(GtkTextBuffer *b, int off, const char *txt, int len,
                       short *attr, GPtrArray *tags) {
    int c = 0, run_c = 0, run = -1;
    const char *p = txt;
    for (;;) {
        int bo = p - txt;
        int a = bo < len ? attr[bo] : -2;
        if (a != run) {
            if (run >= 0) {
                GtkTextIter rs, re;
                gtk_text_buffer_get_iter_at_offset(b, &rs, off + run_c);
                gtk_text_buffer_get_iter_at_offset(b, &re, off + c);
                gtk_text_buffer_apply_tag(b, g_ptr_array_index(tags, run), &rs, &re);
            }
            run = a;
            run_c = c;
        }
        if (bo >= len) break;
        p = g_utf8_next_char(p);
        c++;
    }
}

/* Color line l of a doc, its regions open at the start in `in`; returns
 * the regions still open at its end. */
static guint64 hl_line(Doc *d, int l, guint64 in) {
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_line(d->buf, &s, l);
    /* clear up to the next line: text inserted inside a colored run
     * inherits its tags, a new newline too */
    e = s;
    gtk_text_iter_forward_line(&e);
    stags_remove(d, &s, &e);
    e = s;
    if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
    gchar *txt = gtk_text_buffer_get_slice(d->buf, &s, &e, TRUE);
    int len = strlen(txt);
    if (len > MAX_LINE_HL) { g_free(txt); return in; }
    short *attr = g_new(short, len + 1);
    guint64 open = syn_paint(d->syn, txt, len, in, attr);
    runs_apply(d->buf, gtk_text_iter_get_offset(&s), txt, len, attr, d->stags);
    g_free(attr);
    g_free(txt);
    return open;
}

static gboolean hl_run(gpointer u) {
    Doc *d = u;
    int n = gtk_text_buffer_get_line_count(d->buf);
    if (!d->syn) { d->hl_idle = 0; return G_SOURCE_REMOVE; }
    if ((int)d->st->len != n + 1) {   /* out of step: start over */
        if (dbg()) g_printerr("cocon-edit: line state %u != %d, full recolor\n", d->st->len, n + 1);
        g_array_set_size(d->st, n + 1);
        memset(d->st->data, 0, sizeof(guint64) * (n + 1));
        d->hl_from = 0;
        d->hl_min = n;
    }
    gint64 t0 = g_get_monotonic_time();
    while (d->hl_from < n) {
        int l = d->hl_from++;
        guint64 out = hl_line(d, l, g_array_index(d->st, guint64, l));
        gboolean same = g_array_index(d->st, guint64, l + 1) == out;
        g_array_index(d->st, guint64, l + 1) = out;
        if (same && d->hl_from > d->hl_min) break;
        if (g_get_monotonic_time() - t0 > HL_SLICE_US) return G_SOURCE_CONTINUE;
    }
    d->hl_from = G_MAXINT;
    d->hl_min = -1;
    d->hl_idle = 0;
    return G_SOURCE_REMOVE;
}

static void hl_schedule(Doc *d) {
    if (d->syn && !d->hl_idle)
        d->hl_idle = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, hl_run, d, NULL);
}

/* Keep the line state array in step with the text, before the change */
static void hl_on_insert(GtkTextBuffer *b, GtkTextIter *at, gchar *text, gint len, Doc *d) {
    (void)b;
    if (!d->syn) return;
    int l = gtk_text_iter_get_line(at), n = 0;
    for (int i = 0; i < len; i++) if (text[i] == '\n') n++;
    if (n && l + 1 <= (int)d->st->len) {
        guint64 *z = g_new0(guint64, n);
        g_array_insert_vals(d->st, l + 1, z, n);
        g_free(z);
    }
    if (d->hl_min > l) d->hl_min += n;
    d->hl_from = MIN(d->hl_from, l);
    d->hl_min = MAX(d->hl_min, l + n);
    hl_schedule(d);
}

static void hl_on_delete(GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e, Doc *d) {
    (void)b;
    if (!d->syn) return;
    int l1 = gtk_text_iter_get_line(s), l2 = gtk_text_iter_get_line(e), n = l2 - l1;
    if (n && l2 < (int)d->st->len)
        g_array_remove_range(d->st, l1 + 1, n);
    if (d->hl_min > l2) d->hl_min -= n;
    else if (d->hl_min > l1) d->hl_min = l1;
    d->hl_from = MIN(d->hl_from, l1);
    d->hl_min = MAX(d->hl_min, l1);
    hl_schedule(d);
}

static void syntax_state_sync(void);
static void md_ui_update(Doc *d);

static void doc_set_syntax(Doc *d, Syntax *s) {
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(d->buf, &a, &b);
    stags_remove(d, &a, &b);
    g_ptr_array_set_size(d->stags, 0);
    if (d->hl_idle) { g_source_remove(d->hl_idle); d->hl_idle = 0; }
    d->syn = s;
    if (s) {
        syn_load(s);
        GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(d->buf);
        syn_tags(s, d->buf, view_is_dark(d->view), d->stags);
        /* the find marks stay on top of the syntax colors */
        gtk_text_tag_set_priority(d->t_search, gtk_text_tag_table_get_size(tt) - 1);
        int n = gtk_text_buffer_get_line_count(d->buf);
        g_array_set_size(d->st, n + 1);
        memset(d->st->data, 0, sizeof(guint64) * (n + 1));
        d->hl_from = 0;
        d->hl_min = n;
        hl_schedule(d);
    }
    if (dbg())
        g_printerr("cocon-edit: %s: syntax %s\n", d->name, s ? s->name : "none");
    if (d == cur()) {
        syntax_state_sync();
        status_update();
    }
    md_ui_update(d);
}

static void doc_detect_syntax(Doc *d) {
    GtkTextIter s, e;
    gtk_text_buffer_get_start_iter(d->buf, &s);
    e = s;
    gtk_text_iter_forward_to_line_end(&e);
    gchar *first = gtk_text_buffer_get_text(d->buf, &s, &e, FALSE);
    Syntax *syn = syn_detect(d->file, first);
    g_free(first);
    if (syn != d->syn) doc_set_syntax(d, syn);
    else md_ui_update(d);
}

/* ---- comment toggle: nanorc `comment` is "#", or "<!--|-->" for a
 * prefix and a suffix */

static void comment_toggle(Doc *d) {
    if (d->readonly) return;
    if (!d->syn || !d->syn->comment || !*d->syn->comment) {
        status_msg(_("No comment syntax for this file"));
        return;
    }
    gchar **cm = g_strsplit(d->syn->comment, "|", 2);
    const char *pre = cm[0], *post = cm[1] ? cm[1] : "";
    GtkTextIter s, e;
    gtk_text_buffer_get_selection_bounds(d->buf, &s, &e);
    int first = gtk_text_iter_get_line(&s), last = gtk_text_iter_get_line(&e);
    if (last > first && gtk_text_iter_starts_line(&e)) last--;

    /* all non-blank lines commented: uncomment, else comment at the
     * smallest indent */
    gboolean all = TRUE, any = FALSE;
    int min_ind = G_MAXINT;
    for (int l = first; l <= last; l++) {
        GtkTextIter a, b;
        gtk_text_buffer_get_iter_at_line(d->buf, &a, l);
        b = a;
        if (!gtk_text_iter_ends_line(&b)) gtk_text_iter_forward_to_line_end(&b);
        gchar *t = gtk_text_buffer_get_text(d->buf, &a, &b, FALSE);
        int ind = strspn(t, " \t");
        if (t[ind]) {
            any = TRUE;
            min_ind = MIN(min_ind, ind);
            if (!g_str_has_prefix(t + ind, pre)) all = FALSE;
        }
        g_free(t);
    }
    if (!any) { g_strfreev(cm); return; }
    gtk_text_buffer_begin_user_action(d->buf);
    for (int l = first; l <= last; l++) {
        GtkTextIter a, b;
        gtk_text_buffer_get_iter_at_line(d->buf, &a, l);
        b = a;
        if (!gtk_text_iter_ends_line(&b)) gtk_text_iter_forward_to_line_end(&b);
        gchar *t = gtk_text_buffer_get_text(d->buf, &a, &b, FALSE);
        int ind = strspn(t, " \t");
        if (!t[ind]) { g_free(t); continue; }
        if (all) {
            /* remove "post" (and the blank before it) at the end, then "pre " */
            size_t tl = strlen(t), pl = strlen(post);
            if (pl && tl >= ind + strlen(pre) + pl && g_str_has_suffix(t, post)) {
                int cut = g_utf8_strlen(post, -1);
                if (tl > pl && t[tl - pl - 1] == ' ') cut++;
                GtkTextIter x = b;
                gtk_text_iter_backward_chars(&x, cut);
                gtk_text_buffer_delete(d->buf, &x, &b);
            }
            gtk_text_buffer_get_iter_at_line_offset(d->buf, &a, l, ind);
            b = a;
            gtk_text_iter_forward_chars(&b, g_utf8_strlen(pre, -1));
            if (gtk_text_iter_get_char(&b) == ' ') gtk_text_iter_forward_char(&b);
            gtk_text_buffer_delete(d->buf, &a, &b);
        } else {
            if (*post) {
                gchar *tail = g_strconcat(" ", post, NULL);
                gtk_text_buffer_insert(d->buf, &b, tail, -1);
                g_free(tail);
            }
            gtk_text_buffer_get_iter_at_line_offset(d->buf, &a, l, min_ind);
            gchar *head = g_strconcat(pre, " ", NULL);
            gtk_text_buffer_insert(d->buf, &a, head, -1);
            g_free(head);
        }
        g_free(t);
    }
    gtk_text_buffer_end_user_action(d->buf);
    g_strfreev(cm);
}

/* ---------- markdown viewer ----------
 *
 * A second, read-only GtkTextView per .md doc, rebuilt from the source:
 * a line-based block parser (recursive for quotes and list items), an
 * inline parser for emphasis, code, links and images, tags for the
 * looks. Not a CommonMark test-suite target: what agents and humans
 * write. Code blocks are colored by the syntax engine. */

typedef struct { int line; GtkTextMark *mark; gchar *slug; } VHead;
typedef struct { GtkTextTag *t[12]; int n; } TS;
typedef struct { const char *s; int src; } Ln;   /* a line and its source line */

typedef struct {
    Doc *d;
    GtkTextBuffer *b;
    GHashTable *refs;           /* lowercased label -> url */
    gchar *dir;                 /* the doc folder: relative links, images */
    const char *prefix;         /* list bullet waiting for the item text */
    GtkTextTag *prefix_task;    /* the task tag of that bullet */
    gboolean dark;
    int width;                  /* view width for images and rules */
} Md;


static gboolean is_md(Doc *d) {
    if (d->syn && !strcmp(d->syn->name, "markdown")) return TRUE;
    return d->name && (g_str_has_suffix(d->name, ".md") || g_str_has_suffix(d->name, ".markdown")
                       || g_str_has_suffix(d->name, ".mkd"));
}

static TS ts_add(TS s, GtkTextTag *t) {
    if (t && s.n < 12) s.t[s.n++] = t;
    return s;
}

static GtkTextTag *mtag(Md *m, const char *name) {
    return gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(m->b), name);
}

/* Append text at the end of the view with tags */
static void md_put(Md *m, const char *s, int len, TS ts) {
    if (len < 0) len = strlen(s);
    if (!len) return;
    GtkTextIter a, e;
    gtk_text_buffer_get_end_iter(m->b, &e);
    int off = gtk_text_iter_get_offset(&e);
    gtk_text_buffer_insert(m->b, &e, s, len);
    gtk_text_buffer_get_iter_at_offset(m->b, &a, off);
    gtk_text_buffer_get_end_iter(m->b, &e);
    for (int i = 0; i < ts.n; i++)
        gtk_text_buffer_apply_tag(m->b, ts.t[i], &a, &e);
}

static int md_end(Md *m) {
    return gtk_text_buffer_get_char_count(m->b);
}

static void md_gap(Md *m) {
    TS z = {0};
    md_put(m, "\n", 1, ts_add(z, mtag(m, "pregap")));
}

/* A block starts its first line: the pending list bullet goes first */
static void md_begin(Md *m, TS ts) {
    if (!m->prefix) return;
    TS t = ts_add(ts, m->prefix_task);
    if (m->prefix_task) t = ts_add(t, mtag(m, "task"));
    md_put(m, m->prefix, -1, t);
    m->prefix = NULL;
    m->prefix_task = NULL;
}

/* A per-render tag carrying data (link url, task line): removed on the
 * next render */
static GtkTextTag *md_anon(Md *m, const char *key, gpointer val, GDestroyNotify fr) {
    GtkTextTag *t = gtk_text_buffer_create_tag(m->b, NULL, NULL);
    g_object_set_data_full(G_OBJECT(t), key, val, fr);
    g_ptr_array_add(m->d->manon, t);
    return t;
}

/* Left margin for quote depth q and list depth l, hanging bullet */
static GtkTextTag *md_ind(Md *m, int q, int l) {
    if (!q && !l) return NULL;
    char n[24];
    g_snprintf(n, sizeof n, "ind:%d:%d", q, l);
    GtkTextTag *t = mtag(m, n);
    if (!t) {
        /* list: the bullet hangs 22 px in the margin, a tab stop 22 px
         * from it (Pango counts from the first line) brings the text to
         * the margin, so wrapped lines align under the text */
        t = gtk_text_buffer_create_tag(m->b, n, "left-margin", 24 + q * 18 + l * 26,
                                       "indent", l ? -22 : 0, NULL);
        if (l) {
            PangoTabArray *ta = pango_tab_array_new_with_positions(1, TRUE, PANGO_TAB_LEFT, 22);
            g_object_set(t, "tabs", ta, NULL);
            pango_tab_array_free(ta);
        }
    }
    return t;
}

/* ---- small line tests */

static int lead(const char *s) {
    int c = 0;
    for (; *s == ' ' || *s == '\t'; s++) c += *s == '\t' ? 4 - c % 4 : 1;
    return c;
}

/* Skip up to n columns of blanks */
static const char *skip_cols(const char *s, int n) {
    int c = 0;
    while (c < n && (*s == ' ' || *s == '\t')) {
        c += *s == '\t' ? 4 - c % 4 : 1;
        s++;
    }
    return s;
}

static gboolean is_blank(const char *s) {
    for (; *s; s++) if (*s != ' ' && *s != '\t' && *s != '\r') return FALSE;
    return TRUE;
}

/* ``` or ~~~ (3+) opening a fence; info = first word after it */
static gboolean fence_open(const char *s, char *ch, int *n, gchar **info) {
    if (lead(s) > 3) return FALSE;
    s = skip_cols(s, 3);
    if (*s != '`' && *s != '~') return FALSE;
    int k = 0;
    while (s[k] == *s) k++;
    if (k < 3) return FALSE;
    if (*s == '`' && strchr(s + k, '`')) return FALSE;
    *ch = *s;
    *n = k;
    const char *p = s + k;
    while (*p == ' ' || *p == '\t') p++;
    const char *e = p;
    while (*e && *e != ' ' && *e != '\t' && *e != '{' && *e != '\r') e++;
    *info = g_ascii_strdown(p, e - p);
    return TRUE;
}

static gboolean fence_close(const char *s, char ch, int n) {
    if (lead(s) > 3) return FALSE;
    s = skip_cols(s, 3);
    int k = 0;
    while (s[k] == ch) k++;
    return k >= n && is_blank(s + k);
}

/* # heading: level, text without the #s around */
static gboolean atx(const char *s, int *lv, const char **t, int *tl) {
    if (lead(s) > 3) return FALSE;
    s = skip_cols(s, 3);
    int k = 0;
    while (s[k] == '#') k++;
    if (k < 1 || k > 6 || (s[k] && s[k] != ' ' && s[k] != '\t')) return FALSE;
    const char *p = s + k;
    while (*p == ' ' || *p == '\t') p++;
    const char *e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    const char *h = e;                     /* closing #s after a blank */
    while (h > p && h[-1] == '#') h--;
    if (h < e && (h == p || h[-1] == ' ' || h[-1] == '\t')) {
        e = h;
        while (e > p && (e[-1] == ' ' || e[-1] == '\t')) e--;
    }
    *lv = k;
    *t = p;
    *tl = e - p;
    return TRUE;
}

static gboolean is_hr(const char *s) {
    if (lead(s) > 3) return FALSE;
    s = skip_cols(s, 3);
    char c = *s;
    if (c != '-' && c != '*' && c != '_') return FALSE;
    int k = 0;
    for (; *s; s++) {
        if (*s == c) k++;
        else if (*s != ' ' && *s != '\t' && *s != '\r') return FALSE;
    }
    return k >= 3;
}

/* === or --- under a paragraph line */
static int setext(const char *s) {
    if (lead(s) > 3) return 0;
    s = skip_cols(s, 3);
    char c = *s;
    if (c != '=' && c != '-') return 0;
    while (*s == c) s++;
    return is_blank(s) ? (c == '=' ? 1 : 2) : 0;
}

static gboolean is_quote(const char *s) {
    return lead(s) <= 3 && *skip_cols(s, 3) == '>';
}

/* "- x", "* x", "+ x", "12. x", "3) x": content column, marker in buf */
static gboolean list_item(const char *s, int *ccol, char *mark, int msz, const char **content) {
    int ind = lead(s);
    const char *p = skip_cols(s, ind), *q = p;
    if (*q == '-' || *q == '*' || *q == '+')
        q++;
    else {
        while (*q >= '0' && *q <= '9' && q - p < 9) q++;
        if (q == p || (*q != '.' && *q != ')')) return FALSE;
        q++;
    }
    if (*q && *q != ' ' && *q != '\t') return FALSE;
    int sp = 0;
    const char *r = q;
    while (*r == ' ') { r++; sp++; }
    if (sp > 4 || !*r) { sp = 1; r = *q ? q + 1 : q; }
    *ccol = ind + (q - p) + sp;
    if (content) *content = r;
    g_strlcpy(mark, p, MIN(msz, q - p + 1));
    return TRUE;
}

static gboolean is_html(const char *s) {
    if (lead(s) > 3) return FALSE;
    s = skip_cols(s, 3);
    return s[0] == '<' && (g_ascii_isalpha(s[1]) || s[1] == '/' || s[1] == '!' || s[1] == '?');
}

/* [label]: url */
static gboolean refdef(const char *s, gchar **label, gchar **url) {
    if (lead(s) > 3) return FALSE;
    s = skip_cols(s, 3);
    if (*s != '[' || s[1] == '^') return FALSE;
    const char *e = strstr(s, "]:");
    if (!e || e == s + 1) return FALSE;
    const char *u = e + 2;
    while (*u == ' ' || *u == '\t') u++;
    if (!*u) return FALSE;
    const char *ue = u;
    while (*ue && *ue != ' ' && *ue != '\t') ue++;
    if (label) *label = g_utf8_strdown(s + 1, e - s - 1);
    if (url) {
        if (*u == '<' && ue > u + 1 && ue[-1] == '>') *url = g_strndup(u + 1, ue - u - 2);
        else *url = g_strndup(u, ue - u);
    }
    return TRUE;
}

/* |---|:--:| delimiter row of a table */
static gboolean is_delim_row(const char *s) {
    gboolean dash = FALSE, pipe = FALSE;
    for (; *s; s++) {
        if (*s == '-') dash = TRUE;
        else if (*s == '|') pipe = TRUE;
        else if (*s != ':' && *s != ' ' && *s != '\t' && *s != '\r') return FALSE;
    }
    return dash && pipe;
}

static gboolean starts_block(const char *s) {
    char ch, mk[12];
    int n, cc, lv, tl;
    const char *t;
    gchar *info = NULL;
    if (fence_open(s, &ch, &n, &info)) { g_free(info); return TRUE; }
    return atx(s, &lv, &t, &tl) || is_hr(s) || is_quote(s) || is_html(s)
        || (list_item(s, &cc, mk, sizeof mk, &t) && !is_blank(t));
}

/* ---- inline */

static void md_inline(Md *m, const char *s, int len, TS ts);

/* [text](url "title"), [text][ref], [ref]: at s[i] == '['. Returns the
 * index after the link, or -1; text = s[*a, *b) */
static int link_at(Md *m, const char *s, int len, int i, int *a, int *b, gchar **url) {
    int depth = 0, j;
    for (j = i + 1; j < len; j++) {
        if (s[j] == '\\') { j++; continue; }
        if (s[j] == '`') {
            const char *c = memchr(s + j + 1, '`', len - j - 1);
            if (c) j = c - s;
            continue;
        }
        if (s[j] == '[') depth++;
        else if (s[j] == ']') { if (!depth) break; depth--; }
    }
    if (j >= len) return -1;
    *a = i + 1;
    *b = j;
    int k = j + 1;
    if (k < len && s[k] == '(') {
        int pd = 0, e;
        for (e = k + 1; e < len; e++) {
            if (s[e] == '\\') { e++; continue; }
            if (s[e] == '(') pd++;
            else if (s[e] == ')') { if (!pd) break; pd--; }
        }
        if (e >= len) return -1;
        const char *u = s + k + 1, *ue = s + e;
        while (u < ue && (*u == ' ' || *u == '\t')) u++;
        if (*u == '<') {
            const char *g = memchr(u, '>', ue - u);
            *url = g ? g_strndup(u + 1, g - u - 1) : g_strndup(u, ue - u);
        } else {
            const char *w = u;
            while (w < ue && *w != ' ' && *w != '\t') w++;
            *url = g_strndup(u, w - u);
        }
        return e + 1;
    }
    gchar *label = NULL;
    int end = j + 1;
    if (k < len && s[k] == '[') {
        const char *c = memchr(s + k + 1, ']', len - k - 1);
        if (!c) return -1;
        label = c == s + k + 1 ? g_utf8_strdown(s + i + 1, j - i - 1)
                               : g_utf8_strdown(s + k + 1, c - s - k - 1);
        end = c - s + 1;
    } else
        label = g_utf8_strdown(s + i + 1, j - i - 1);
    const char *u = m && m->refs ? g_hash_table_lookup(m->refs, label) : NULL;
    g_free(label);
    if (!u) return -1;
    *url = g_strdup(u);
    return end;
}

/* The text a reader sees: for table widths, the outline, slugs */
static gchar *md_plain(const char *s, int len) {
    GString *o = g_string_new(NULL);
    for (int i = 0; i < len; i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < len && g_ascii_ispunct(s[i + 1])) {
            g_string_append_c(o, s[++i]);
        } else if (c == '`' || c == '*' || c == '~') {
            continue;
        } else if (c == '_' && (i == 0 || i + 1 >= len || !g_ascii_isalnum(s[i - 1])
                                || !g_ascii_isalnum(s[i + 1]))) {
            continue;
        } else if (c == '[' || (c == '!' && i + 1 < len && s[i + 1] == '[')) {
            int a, b, at = c == '!' ? i + 1 : i;
            gchar *u = NULL;
            int e = link_at(NULL, s, len, at, &a, &b, &u);
            g_free(u);
            if (e > 0) {
                gchar *t = md_plain(s + a, b - a);
                g_string_append(o, t);
                g_free(t);
                i = e - 1;
            } else
                g_string_append_c(o, c);
        } else
            g_string_append_c(o, c);
    }
    return g_string_free(o, FALSE);
}

static void md_image(Md *m, const char *alt, int alen, const char *url, TS ts) {
    if (!strstr(url, "://") && m->dir) {
        gchar *u = g_uri_unescape_string(url, NULL);
        gchar *path = g_path_is_absolute(u ? u : url) ? g_strdup(u ? u : url)
                                                      : g_build_filename(m->dir, u ? u : url, NULL);
        g_free(u);
        int w, h;
        if (gdk_pixbuf_get_file_info(path, &w, &h)) {
            int maxw = MAX(m->width - 80, 200);
            GdkPixbuf *pb = w > maxw ? gdk_pixbuf_new_from_file_at_scale(path, maxw, -1, TRUE, NULL)
                                     : gdk_pixbuf_new_from_file(path, NULL);
            if (pb) {
                GtkTextIter e;
                gtk_text_buffer_get_end_iter(m->b, &e);
                gtk_text_buffer_insert_pixbuf(m->b, &e, pb);
                g_object_unref(pb);
                g_free(path);
                return;
            }
        }
        g_free(path);
    }
    /* remote or missing: the alt text, a link to the image */
    TS t = ts_add(ts_add(ts, mtag(m, "link")), md_anon(m, "url", g_strdup(url), g_free));
    md_put(m, "🖼 ", -1, t);
    if (alen) md_put(m, alt, alen, t);
    else md_put(m, url, -1, t);
}

/* A link; the text of [text](url) is markdown, an autolink's is not */
static void md_link(Md *m, const char *url, const char *text, int tlen, gboolean md, TS ts) {
    TS t = ts_add(ts_add(ts, mtag(m, "link")), md_anon(m, "url", g_strdup(url), g_free));
    if (md) md_inline(m, text, tlen, t);
    else md_put(m, text, tlen, t);
}

static void md_inline(Md *m, const char *s, int len, TS ts) {
    int i = 0, start = 0;
#define FLUSH() do { if (i > start) md_put(m, s + start, i - start, ts); } while (0)
    while (i < len) {
        char c = s[i];
        if (c == '\\' && i + 1 < len && g_ascii_ispunct(s[i + 1])) {
            FLUSH();
            md_put(m, s + i + 1, 1, ts);
            i += 2;
            start = i;
            continue;
        }
        if (c == '`') {
            int n = 0;
            while (i + n < len && s[i + n] == '`') n++;
            int j = i + n, found = -1;
            while (j < len) {
                if (s[j] == '`') {
                    int k = 0;
                    while (j + k < len && s[j + k] == '`') k++;
                    if (k == n) { found = j; break; }
                    j += k;
                } else
                    j++;
            }
            if (found < 0) { i += n; continue; }
            FLUSH();
            int a = i + n, b = found;
            if (b - a >= 2 && s[a] == ' ' && s[b - 1] == ' ') { a++; b--; }
            md_put(m, s + a, b - a, ts_add(ts, mtag(m, "code")));
            i = found + n;
            start = i;
            continue;
        }
        if ((c == '[') || (c == '!' && i + 1 < len && s[i + 1] == '[')) {
            int a, b, at = c == '!' ? i + 1 : i;
            gchar *url = NULL;
            int e = link_at(m, s, len, at, &a, &b, &url);
            if (e > 0) {
                FLUSH();
                if (c == '!') md_image(m, s + a, b - a, url, ts);
                else md_link(m, url, s + a, b - a, TRUE, ts);
                g_free(url);
                i = e;
                start = i;
                continue;
            }
            g_free(url);
            i++;
            continue;
        }
        if (c == '<') {                     /* <https://...> <mail@host> */
            const char *g = memchr(s + i, '>', len - i);
            if (g) {
                gchar *in = g_strndup(s + i + 1, g - s - i - 1);
                gboolean uri = g_regex_match_simple("^[a-zA-Z][a-zA-Z0-9+.-]{1,31}:[^ <>]*$", in, 0, 0);
                gboolean mail = !uri && g_regex_match_simple("^[^ @<>]+@[^ @<>]+\\.[a-zA-Z]+$", in, 0, 0);
                if (uri || mail) {
                    FLUSH();
                    gchar *u = mail ? g_strconcat("mailto:", in, NULL) : g_strdup(in);
                    md_link(m, u, in, strlen(in), FALSE, ts);
                    g_free(u);
                    g_free(in);
                    i = g - s + 1;
                    start = i;
                    continue;
                }
                g_free(in);
            }
            i++;
            continue;
        }
        if (c == 'h' && (i == 0 || (!g_ascii_isalnum(s[i - 1]) && s[i - 1] != '/'))
            && (!strncmp(s + i, "http://", MIN(7, len - i)) || !strncmp(s + i, "https://", MIN(8, len - i)))
            && len - i > 8) {
            int e = i;
            while (e < len && s[e] != ' ' && s[e] != '\t' && s[e] != '<' && s[e] != '\n') e++;
            while (e > i && strchr(".,;:!?)'\"*_", s[e - 1])) {
                if (s[e - 1] == ')') {      /* keep a balanced (...) */
                    int o = 0, cl = 0;
                    for (int k = i; k < e; k++) { if (s[k] == '(') o++; else if (s[k] == ')') cl++; }
                    if (o >= cl) break;
                }
                e--;
            }
            FLUSH();
            gchar *u = g_strndup(s + i, e - i);
            md_link(m, u, u, e - i, FALSE, ts);
            g_free(u);
            i = e;
            start = i;
            continue;
        }
        if (c == '*' || c == '_' || c == '~') {
            int n = 0;
            while (i + n < len && s[i + n] == c) n++;
            int use = c == '~' ? (n >= 2 ? 2 : 0) : MIN(n, 3);
            gboolean left = i + n < len && s[i + n] != ' ' && s[i + n] != '\t' && s[i + n] != '\n';
            if (c == '_' && i > 0 && g_ascii_isalnum(s[i - 1])) left = FALSE;
            int close = -1;
            if (use && left) {
                for (int j = i + n; j + use <= len; j++) {
                    if (s[j] == '\\') { j++; continue; }
                    if (s[j] == '`') {
                        const char *q = memchr(s + j + 1, '`', len - j - 1);
                        if (q) j = q - s;
                        continue;
                    }
                    if (s[j] != c) continue;
                    int k = 0;
                    while (j + k < len && s[j + k] == c) k++;
                    if (k >= use && s[j - 1] != ' ' && s[j - 1] != '\t'
                        && !(c == '_' && j + k < len && g_ascii_isalnum(s[j + k]))
                        && j > i + use) {
                        close = j;
                        break;
                    }
                    j += k - 1;
                }
            }
            if (close < 0) { i += n; continue; }
            FLUSH();
            TS t = ts;
            if (c == '~') t = ts_add(t, mtag(m, "s"));
            else {
                if (use >= 2) t = ts_add(t, mtag(m, "b"));
                if (use != 2) t = ts_add(t, mtag(m, "i"));
            }
            /* extra delimiters (****x****) stay literal */
            if (n > use) md_put(m, s + i, n - use, ts);
            md_inline(m, s + i + n, close - i - n, t);
            i = close + use;
            start = i;
            continue;
        }
        i++;
    }
    FLUSH();
#undef FLUSH
}

/* ---- blocks */

static gchar *md_slug(const char *text, int len) {
    gchar *p = md_plain(text, len), *low = g_utf8_strdown(p, -1);
    GString *o = g_string_new(NULL);
    for (const char *c = low; *c; c = g_utf8_next_char(c)) {
        gunichar u = g_utf8_get_char(c);
        if (g_unichar_isalnum(u) || u == '-' || u == '_') g_string_append_unichar(o, u);
        else if (u == ' ') g_string_append_c(o, '-');
    }
    g_free(p);
    g_free(low);
    return g_string_free(o, FALSE);
}

static void md_heading(Md *m, const char *t, int tl, int lv, int src, TS ctx) {
    char hn[4];
    g_snprintf(hn, sizeof hn, "h%d", lv);
    TS ts = ts_add(ctx, mtag(m, hn));
    md_begin(m, ts);
    GtkTextIter at;
    gtk_text_buffer_get_end_iter(m->b, &at);
    VHead vh = { src, gtk_text_buffer_create_mark(m->b, NULL, &at, TRUE), md_slug(t, tl) };
    g_array_append_val(m->d->vheads, vh);
    md_inline(m, t, tl, ts);
    md_put(m, "\n", 1, ts);
}

static void on_copy_code(GtkButton *b, gpointer u) {
    (void)u;
    gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),
                           g_object_get_data(G_OBJECT(b), "code"), -1);
    status_msg(_("Code copied"));
}

/* Fence info -> syntax: our aliases, a name, then a file extension */
static Syntax *md_lang(const char *info) {
    static const char *alias[][2] = {
        { "bash", "sh" }, { "shell", "sh" }, { "console", "sh" }, { "zsh", "sh" },
        { "ash", "sh" }, { "ksh", "sh" }, { "receipt", "sh" }, { "h", "c" }, { "cpp", "c" },
        { "c++", "c" }, { "cc", "c" }, { "py", "python" }, { "js", "javascript" },
        { "md", "markdown" }, { "diff", "patch" }, { "make", "makefile" }, { "yml", "yaml" },
    };
    if (!info || !*info) return NULL;
    const char *n = info;
    for (guint i = 0; i < G_N_ELEMENTS(alias); i++)
        if (!strcmp(info, alias[i][0])) n = alias[i][1];
    Syntax *s = syn_find(n);
    if (!s) {
        gchar *fake = g_strconcat("/x.", info, NULL);
        GFile *f = g_file_new_for_path(fake);
        s = syn_detect(f, NULL);
        g_object_unref(f);
        g_free(fake);
    }
    if (s) syn_load(s);
    return s;
}

static void md_code(Md *m, Ln *L, int n, const char *info, int dedent, TS ctx) {
    GString *code = g_string_new(NULL);
    for (int i = 0; i < n; i++) {
        g_string_append(code, skip_cols(L[i].s, dedent));
        if (i + 1 < n) g_string_append_c(code, '\n');
    }
    /* header: the language and a Copy button */
    TS th = ts_add(ctx, mtag(m, "prehead"));
    md_begin(m, th);
    md_put(m, info && *info ? info : "code", -1, ts_add(th, mtag(m, "dim")));
    md_put(m, "   ", -1, th);
    GtkTextIter e;
    gtk_text_buffer_get_end_iter(m->b, &e);
    GtkTextChildAnchor *an = gtk_text_buffer_create_child_anchor(m->b, &e);
    GtkWidget *bt = gtk_button_new_with_label(_("Copy"));
    gtk_button_set_relief(GTK_BUTTON(bt), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(bt), "cocon-copy");
    gtk_widget_set_focus_on_click(bt, FALSE);
    gtk_widget_set_tooltip_text(bt, _("Copy the code"));
    g_object_set_data_full(G_OBJECT(bt), "code", g_strdup(code->str), g_free);
    g_signal_connect(bt, "clicked", G_CALLBACK(on_copy_code), NULL);
    gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(m->d->mview), bt, an);
    gtk_widget_show(bt);
    md_put(m, "\n", 1, th);

    Syntax *sy = md_lang(info);
    GPtrArray *tags = g_ptr_array_new();
    if (sy) syn_tags(sy, m->b, m->dark, tags);
    TS tp = ts_add(ctx, mtag(m, "pre"));
    guint64 st = 0;
    gchar **lines = g_strsplit(code->str, "\n", -1);
    int last = md_end(m);
    for (int i = 0; lines[i]; i++) {
        int off = md_end(m), len = strlen(lines[i]);
        last = off;
        md_put(m, lines[i], len, tp);
        if (sy && len && len <= MAX_LINE_HL) {
            short *attr = g_new(short, len + 1);
            st = syn_paint(sy, lines[i], len, st, attr);
            runs_apply(m->b, off, lines[i], len, attr, tags);
            g_free(attr);
        }
        md_put(m, "\n", 1, tp);
    }
    /* space after the block: on its last line */
    GtkTextIter a;
    gtk_text_buffer_get_iter_at_offset(m->b, &a, last);
    gtk_text_buffer_get_end_iter(m->b, &e);
    gtk_text_buffer_apply_tag(m->b, mtag(m, "prelast"), &a, &e);
    md_gap(m);
    g_strfreev(lines);
    g_ptr_array_free(tags, TRUE);
    g_string_free(code, TRUE);
}

static void md_hr(Md *m, TS ctx) {
    TS t = ts_add(ctx, mtag(m, "hr"));
    md_begin(m, t);
    GtkTextIter e;
    gtk_text_buffer_get_end_iter(m->b, &e);
    GtkTextChildAnchor *an = gtk_text_buffer_create_child_anchor(m->b, &e);
    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_size_request(sep, MAX(m->width - 72, 100), 1);
    gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(m->d->mview), sep, an);
    gtk_widget_show(sep);
    g_ptr_array_add(m->d->mhrs, sep);
    gtk_text_buffer_get_end_iter(m->b, &e);
    md_put(m, "\n", 1, t);
    GtkTextIter a;
    gtk_text_buffer_get_iter_at_offset(m->b, &a, md_end(m) - 2);
    gtk_text_buffer_get_end_iter(m->b, &e);
    gtk_text_buffer_apply_tag(m->b, mtag(m, "hr"), &a, &e);
}

/* Cells of a table row, the outer pipes dropped, \| kept */
static GPtrArray *row_cells(const char *s) {
    GPtrArray *c = g_ptr_array_new_with_free_func(g_free);
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '|') s++;
    GString *cur = g_string_new(NULL);
    gboolean code = FALSE;
    for (; *s && *s != '\r'; s++) {
        if (*s == '\\' && s[1] == '|') { g_string_append_c(cur, '|'); s++; continue; }
        if (*s == '`') code = !code;
        if (*s == '|' && !code) {
            g_ptr_array_add(c, g_strstrip(g_string_free(cur, FALSE)));
            cur = g_string_new(NULL);
            continue;
        }
        g_string_append_c(cur, *s);
    }
    gchar *last = g_strstrip(g_string_free(cur, FALSE));
    if (*last) g_ptr_array_add(c, last);
    else g_free(last);
    return c;
}

static void md_table(Md *m, Ln *L, int n, TS ctx) {
    GPtrArray *al = row_cells(L[1].s);
    int ncol = al->len;
    GPtrArray **rows = g_new0(GPtrArray *, n);
    int *w = g_new0(int, ncol);
    for (int r = 0; r < n; r++) {
        if (r == 1) continue;
        rows[r] = row_cells(L[r].s);
        for (int c = 0; c < ncol && c < (int)rows[r]->len; c++) {
            const char *cell = g_ptr_array_index(rows[r], c);
            gchar *p = md_plain(cell, strlen(cell));
            w[c] = MAX(w[c], (int)g_utf8_strlen(p, -1));
            g_free(p);
        }
    }
    TS tt = ts_add(ctx, mtag(m, "table"));
    TS dim = ts_add(tt, mtag(m, "dim"));
    int last = 0;
    for (int r = 0; r < n; r++) {
        if (r == 1) {           /* the rule under the header */
            for (int c = 0; c < ncol; c++) {
                GString *g = g_string_new(NULL);
                for (int k = 0; k < w[c] + 2; k++) g_string_append(g, "─");
                md_put(m, g->str, g->len, dim);
                if (c + 1 < ncol) md_put(m, "┼", -1, dim);
                g_string_free(g, TRUE);
            }
            md_put(m, "\n", 1, tt);
            continue;
        }
        last = md_end(m);
        md_begin(m, tt);
        TS cell_ts = r == 0 ? ts_add(tt, mtag(m, "thead")) : tt;
        for (int c = 0; c < ncol; c++) {
            const char *cell = c < (int)rows[r]->len ? g_ptr_array_index(rows[r], c) : "";
            gchar *p = md_plain(cell, strlen(cell));
            int pad = w[c] - g_utf8_strlen(p, -1), before = 0;
            g_free(p);
            const char *a = g_ptr_array_index(al, c);
            size_t alen = strlen(a);
            gboolean lc = a[0] == ':', rc = alen && a[alen - 1] == ':';
            if (rc && lc) before = pad / 2;
            else if (rc) before = pad;
            gchar *sp1 = g_strnfill(before + 1, ' '), *sp2 = g_strnfill(pad - before + 1, ' ');
            md_put(m, sp1, -1, tt);
            md_inline(m, cell, strlen(cell), cell_ts);
            md_put(m, sp2, -1, tt);
            g_free(sp1);
            g_free(sp2);
            if (c + 1 < ncol) md_put(m, "│", -1, dim);
        }
        md_put(m, "\n", 1, tt);
    }
    GtkTextIter a, e;
    gtk_text_buffer_get_iter_at_offset(m->b, &a, last);
    gtk_text_buffer_get_end_iter(m->b, &e);
    gtk_text_buffer_apply_tag(m->b, mtag(m, "prelast"), &a, &e);
    for (int r = 0; r < n; r++) if (rows[r]) g_ptr_array_free(rows[r], TRUE);
    g_free(rows);
    g_free(w);
    g_ptr_array_free(al, TRUE);
}

static void md_blocks(Md *m, Ln *L, int n, TS ctx, int q, int lvl);

/* A list item from L[0]: returns the lines it takes */
static int md_item(Md *m, Ln *L, int n, TS ctx, int q, int lvl) {
    int cc;
    char mk[12];
    const char *content;
    list_item(L[0].s, &cc, mk, sizeof mk, &content);
    GArray *in = g_array_new(FALSE, FALSE, sizeof(Ln));
    Ln first = { content, L[0].src };
    g_array_append_val(in, first);
    int j = 1;
    while (j < n) {
        const char *t = L[j].s;
        if (is_blank(t)) {
            int k = j;
            while (k < n && is_blank(L[k].s)) k++;
            if (k < n && lead(L[k].s) >= cc) {
                for (; j < k; j++) {
                    Ln b = { "", L[j].src };
                    g_array_append_val(in, b);
                }
                continue;
            }
            break;
        }
        if (lead(t) >= cc) {
            Ln x = { skip_cols(t, cc), L[j].src };
            g_array_append_val(in, x);
            j++;
            continue;
        }
        /* lazy continuation of the item's paragraph */
        const char *prev = g_array_index(in, Ln, in->len - 1).s;
        if (!is_blank(prev) && !starts_block(t) && !setext(t)) {
            Ln x = { t, L[j].src };
            g_array_append_val(in, x);
            j++;
            continue;
        }
        break;
    }
    /* the bullet: number, a glyph per depth, or a task box */
    static const char *glyph[] = { "•\t", "◦\t", "▪\t" };
    gchar *bullet;
    Ln *f = &g_array_index(in, Ln, 0);
    if (mk[0] >= '0' && mk[0] <= '9')
        bullet = g_strdup_printf("%s\t", mk);
    else
        bullet = g_strdup(glyph[lvl % 3]);
    m->prefix_task = NULL;
    if ((f->s[0] == '[' && (f->s[1] == ' ' || f->s[1] == 'x' || f->s[1] == 'X') && f->s[2] == ']')
        && (f->s[3] == ' ' || !f->s[3])) {
        g_free(bullet);
        bullet = g_strdup(f->s[1] == ' ' ? "☐\t" : "☑\t");
        m->prefix_task = md_anon(m, "task", GINT_TO_POINTER(f->src + 1), NULL);
        f->s += f->s[3] ? 4 : 3;
    }
    m->prefix = bullet;
    md_blocks(m, (Ln *)in->data, in->len, ctx, q, lvl + 1);
    if (m->prefix) {                    /* empty item */
        TS t = ts_add(ctx, md_ind(m, q, lvl + 1));
        md_begin(m, t);
        md_put(m, "\n", 1, t);
    }
    g_free(bullet);
    g_array_free(in, TRUE);
    return j;
}

static void md_blocks(Md *m, Ln *L, int n, TS ctx, int q, int lvl) {
    GtkTextTag *ind = md_ind(m, q, lvl);
    TS base = ts_add(ctx, ind);
    for (int i = 0; i < n;) {
        const char *s = L[i].s;
        char ch, mk[12];
        int fl, lv, tl, cc;
        const char *t;
        gchar *info = NULL;
        if (is_blank(s) || refdef(s, NULL, NULL)) { i++; continue; }
        if (fence_open(s, &ch, &fl, &info)) {
            int j = i + 1;
            while (j < n && !fence_close(L[j].s, ch, fl)) j++;
            md_code(m, L + i + 1, j - i - 1, info, lead(s), base);
            g_free(info);
            i = j < n ? j + 1 : j;
            continue;
        }
        if (atx(s, &lv, &t, &tl)) {
            md_heading(m, t, tl, lv, L[i].src, base);
            i++;
            continue;
        }
        if (is_hr(s)) {
            md_hr(m, base);
            i++;
            continue;
        }
        if (strchr(s, '|') && i + 1 < n && is_delim_row(L[i + 1].s)) {
            int j = i + 2;
            while (j < n && !is_blank(L[j].s) && strchr(L[j].s, '|')) j++;
            md_table(m, L + i, j - i, base);
            i = j;
            continue;
        }
        if (is_quote(s)) {
            GArray *in = g_array_new(FALSE, FALSE, sizeof(Ln));
            int j = i;
            while (j < n && !is_blank(L[j].s)) {
                const char *x = L[j].s;
                if (is_quote(x)) {
                    x = skip_cols(x, 3) + 1;
                    if (*x == ' ') x++;
                } else if (starts_block(x))
                    break;
                Ln l = { x, L[j].src };
                g_array_append_val(in, l);
                j++;
            }
            md_blocks(m, (Ln *)in->data, in->len, ts_add(ctx, mtag(m, "quote")), q + 1, lvl);
            g_array_free(in, TRUE);
            i = j;
            continue;
        }
        if (list_item(s, &cc, mk, sizeof mk, NULL)) {
            i += md_item(m, L + i, n - i, ctx, q, lvl);
            continue;
        }
        if (lead(s) >= 4) {                 /* indented code */
            int j = i;
            while (j < n && (lead(L[j].s) >= 4 || is_blank(L[j].s))) j++;
            int k = j;
            while (k > i && is_blank(L[k - 1].s)) k--;
            md_code(m, L + i, k - i, NULL, 4, base);
            i = j;
            continue;
        }
        if (is_html(s)) {
            TS t = ts_add(base, mtag(m, "raw"));
            md_begin(m, t);
            for (; i < n && !is_blank(L[i].s); i++) {
                md_put(m, L[i].s, -1, t);
                md_put(m, "\n", 1, t);
            }
            continue;
        }
        /* paragraph, or a setext heading */
        int j = i + 1, sx = 0;
        while (j < n && !is_blank(L[j].s)) {
            if ((sx = setext(L[j].s))) break;
            if (starts_block(L[j].s)) break;
            if (strchr(L[j].s, '|') && j + 1 < n && is_delim_row(L[j + 1].s)) break;
            j++;
        }
        GString *p = g_string_new(NULL);
        for (int k = i; k < j; k++) {
            const char *x = L[k].s;
            while (*x == ' ' || *x == '\t') x++;
            size_t xl = strlen(x);
            while (xl && x[xl - 1] == '\r') xl--;
            gboolean hard = (xl >= 2 && x[xl - 1] == ' ' && x[xl - 2] == ' ')
                            || (xl && x[xl - 1] == '\\');
            if (xl && x[xl - 1] == '\\') xl--;
            while (xl && (x[xl - 1] == ' ' || x[xl - 1] == '\t')) xl--;
            g_string_append_len(p, x, xl);
            /* a hard break: U+2028 ends the line, not the paragraph */
            if (k + 1 < j) g_string_append(p, hard ? "\xe2\x80\xa8" : " ");
        }
        if (sx) {
            md_heading(m, p->str, p->len, sx, L[i].src, base);
            i = j + 1;
        } else {
            TS t = ts_add(base, mtag(m, lvl ? "pl" : "p"));
            md_begin(m, t);
            md_inline(m, p->str, p->len, t);
            md_put(m, "\n", 1, t);
            i = j;
        }
        g_string_free(p, TRUE);
    }
}

static void md_frontmatter(Md *m, Ln *L, int n) {
    TS t = ts_add((TS){ { 0 }, 0 }, mtag(m, "fm"));
    for (int i = 0; i < n; i++) {
        const char *s = L[i].s, *c = strchr(s, ':');
        if (c && c > s && lead(s) == 0) {
            md_put(m, s, c - s + 1, ts_add(t, mtag(m, "fmkey")));
            md_put(m, c + 1, -1, t);
        } else
            md_put(m, s, -1, t);
        md_put(m, "\n", 1, t);
    }
    GtkTextIter a, e;
    gtk_text_buffer_get_iter_at_offset(m->b, &a, md_end(m) - 1);
    gtk_text_buffer_get_end_iter(m->b, &e);
    gtk_text_buffer_apply_tag(m->b, mtag(m, "prelast"), &a, &e);
    md_gap(m);
}

static void md_tags_create(GtkTextBuffer *b) {
    gtk_text_buffer_create_tag(b, "p", "pixels-below-lines", 9, NULL);
    gtk_text_buffer_create_tag(b, "pl", "pixels-below-lines", 3, NULL);
    static const double sc[] = { 1.75, 1.45, 1.25, 1.1, 1.0, 0.95 };
    for (int i = 0; i < 6; i++) {
        char n[4];
        g_snprintf(n, sizeof n, "h%d", i + 1);
        gtk_text_buffer_create_tag(b, n, "weight", PANGO_WEIGHT_BOLD, "scale", sc[i],
            "pixels-above-lines", i < 2 ? 16 : 10, "pixels-below-lines", i < 2 ? 8 : 5, NULL);
    }
    gtk_text_buffer_create_tag(b, "b", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(b, "i", "style", PANGO_STYLE_ITALIC, NULL);
    gtk_text_buffer_create_tag(b, "s", "strikethrough", TRUE, NULL);
    gtk_text_buffer_create_tag(b, "code", "family", "monospace", NULL);
    gtk_text_buffer_create_tag(b, "pre", "family", "monospace", "wrap-mode", GTK_WRAP_WORD_CHAR,
        "left-margin", 40, NULL);
    gtk_text_buffer_create_tag(b, "prehead", "family", "monospace", "scale", 0.85,
        "left-margin", 40, "pixels-above-lines", 4, NULL);
    gtk_text_buffer_create_tag(b, "prelast", "pixels-below-lines", 8, NULL);
    /* half a line with no background after a boxed block (code, front
     * matter): the box padding is painted, this gap is not */
    gtk_text_buffer_create_tag(b, "pregap", "scale", 0.5, NULL);
    gtk_text_buffer_create_tag(b, "quote", NULL);
    gtk_text_buffer_create_tag(b, "link", "underline", PANGO_UNDERLINE_SINGLE, NULL);
    gtk_text_buffer_create_tag(b, "table", "family", "monospace", "wrap-mode", GTK_WRAP_NONE,
        "left-margin", 40, NULL);
    gtk_text_buffer_create_tag(b, "thead", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(b, "fm", "family", "monospace", "scale", 0.9,
        "left-margin", 40, NULL);
    gtk_text_buffer_create_tag(b, "fmkey", "weight", PANGO_WEIGHT_BOLD, NULL);
    gtk_text_buffer_create_tag(b, "hr", "pixels-above-lines", 6, "pixels-below-lines", 10, NULL);
    gtk_text_buffer_create_tag(b, "dim", NULL);
    gtk_text_buffer_create_tag(b, "raw", "family", "monospace", NULL);
    gtk_text_buffer_create_tag(b, "task", "scale", 1.1, NULL);
}

/* Colors of the view tags from the theme */
static void md_recolor(Doc *d) {
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->mview));
    GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(b);
    GtkStyleContext *sc = gtk_widget_get_style_context(d->mview);
    GdkRGBA fg, c;
    gtk_style_context_get_color(sc, gtk_style_context_get_state(sc), &fg);
    gboolean dark = view_is_dark(d->mview);
    c = fg; c.alpha = 0.07;
    g_object_set(gtk_text_tag_table_lookup(tt, "pre"), "paragraph-background-rgba", &c, NULL);
    g_object_set(gtk_text_tag_table_lookup(tt, "prehead"), "paragraph-background-rgba", &c, NULL);
    g_object_set(gtk_text_tag_table_lookup(tt, "fm"), "paragraph-background-rgba", &c, NULL);
    c.alpha = 0.10;
    g_object_set(gtk_text_tag_table_lookup(tt, "code"), "background-rgba", &c, NULL);
    c = fg; c.alpha = 0.55;
    g_object_set(gtk_text_tag_table_lookup(tt, "dim"), "foreground-rgba", &c, NULL);
    g_object_set(gtk_text_tag_table_lookup(tt, "raw"), "foreground-rgba", &c, NULL);
    gdk_rgba_parse(&c, dark ? "#8cc8ff" : "#1565c0");
    g_object_set(gtk_text_tag_table_lookup(tt, "link"), "foreground-rgba", &c, NULL);
    gdk_rgba_parse(&c, dark ? "#e5c07b" : "#a86f00");
    g_object_set(gtk_text_tag_table_lookup(tt, "task"), "foreground-rgba", &c, NULL);
    c.alpha = 0.08;
    gdk_rgba_parse(&c, dark ? "#61afef" : "#1d5fbf");
    c.alpha = 0.10;
    g_object_set(gtk_text_tag_table_lookup(tt, "quote"), "paragraph-background-rgba", &c, NULL);
    buffer_recolor(b, dark);
}

static void md_clear(Doc *d) {
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->mview));
    for (guint i = 0; i < d->vheads->len; i++) {
        VHead *v = &g_array_index(d->vheads, VHead, i);
        gtk_text_buffer_delete_mark(b, v->mark);
        g_free(v->slug);
    }
    g_array_set_size(d->vheads, 0);
    GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(b);
    gtk_text_buffer_set_text(b, "", 0);
    for (guint i = 0; i < d->manon->len; i++)
        gtk_text_tag_table_remove(tt, g_ptr_array_index(d->manon, i));
    g_ptr_array_set_size(d->manon, 0);
    g_ptr_array_set_size(d->mhrs, 0);
}

static void md_render(Doc *d) {
    md_clear(d);
    Md m = { d, gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->mview)), NULL, NULL, NULL, NULL,
             view_is_dark(d->mview), gtk_widget_get_allocated_width(d->mview) };
    if (m.width < 100) m.width = 760;
    if (d->file) {
        GFile *p = g_file_get_parent(d->file);
        m.dir = p ? g_file_get_path(p) : NULL;
        if (p) g_object_unref(p);
    }
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gchar *text = gtk_text_buffer_get_text(d->buf, &s, &e, FALSE);
    gchar **lines = g_strsplit(text, "\n", -1);
    int n = g_strv_length(lines);
    Ln *L = g_new(Ln, n + 1);
    for (int i = 0; i < n; i++) { L[i].s = lines[i]; L[i].src = i; }

    /* reference links, outside fences */
    m.refs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    gboolean infence = FALSE;
    char fch = 0;
    int flen = 0;
    for (int i = 0; i < n; i++) {
        char ch;
        int fl;
        gchar *info = NULL, *lab, *url;
        if (infence) {
            if (fence_close(lines[i], fch, flen)) infence = FALSE;
        } else if (fence_open(lines[i], &ch, &fl, &info)) {
            infence = TRUE;
            fch = ch;
            flen = fl;
        } else if (refdef(lines[i], &lab, &url))
            g_hash_table_insert(m.refs, lab, url);
        g_free(info);
    }
    int start = 0;
    if (n > 1 && (!strcmp(lines[0], "---") || !strcmp(lines[0], "---\r"))) {
        int j = 1;
        while (j < n && strcmp(lines[j], "---") && strcmp(lines[j], "...")
               && strcmp(lines[j], "---\r")) j++;
        if (j < n) {
            md_frontmatter(&m, L + 1, j - 1);
            start = j + 1;
        }
    }
    md_blocks(&m, L + start, n - start, (TS){ { 0 }, 0 }, 0, 0);

    GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(m.b);
    gtk_text_tag_set_priority(d->mt_search, gtk_text_tag_table_get_size(tt) - 1);
    g_hash_table_destroy(m.refs);
    g_free(m.dir);
    g_free(L);
    g_strfreev(lines);
    g_free(text);
}

/* ---- outline: the headings of the source, for both modes */

typedef struct { int level, line; gchar *text; } Head;

static GArray *md_scan(Doc *d) {
    GArray *h = g_array_new(FALSE, FALSE, sizeof(Head));
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gchar *text = gtk_text_buffer_get_text(d->buf, &s, &e, FALSE);
    gchar **l = g_strsplit(text, "\n", -1);
    gboolean infence = FALSE;
    char fch = 0;
    int flen = 0, i = 0, n = g_strv_length(l);
    if (n > 1 && !strcmp(l[0], "---")) {
        int j = 1;
        while (j < n && strcmp(l[j], "---") && strcmp(l[j], "...")) j++;
        if (j < n) i = j + 1;
    }
    for (; i < n; i++) {
        char ch;
        int fl, lv, tl;
        const char *t;
        gchar *info = NULL;
        if (infence) {
            if (fence_close(l[i], fch, flen)) infence = FALSE;
            continue;
        }
        if (fence_open(l[i], &ch, &fl, &info)) {
            g_free(info);
            infence = TRUE;
            fch = ch;
            flen = fl;
            continue;
        }
        Head hd = { 0, i, NULL };
        if (atx(l[i], &lv, &t, &tl)) {
            hd.level = lv;
            hd.text = md_plain(t, tl);
        } else if (i > 0 && (lv = setext(l[i])) && !is_blank(l[i - 1]) && !starts_block(l[i - 1])
                   && !is_hr(l[i - 1]) && lead(l[i - 1]) < 4) {
            hd.level = lv;
            hd.line = i - 1;
            gchar *x = g_strstrip(g_strdup(l[i - 1]));
            hd.text = md_plain(x, strlen(x));
            g_free(x);
        }
        if (hd.text) g_array_append_val(h, hd);
    }
    g_strfreev(l);
    g_free(text);
    return h;
}

static void outline_fill(Doc *d) {
    if (!d->outline) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(d->outline));
    for (GList *r = rows; r; r = r->next) gtk_widget_destroy(r->data);
    g_list_free(rows);
    GArray *h = md_scan(d);
    for (guint i = 0; i < h->len; i++) {
        Head *hd = &g_array_index(h, Head, i);
        GtkWidget *l = gtk_label_new(hd->text);
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_widget_set_margin_start(l, 8 + (hd->level - 1) * 12);
        gtk_widget_set_margin_end(l, 6);
        gtk_widget_set_margin_top(l, 2);
        gtk_widget_set_margin_bottom(l, 2);
        if (hd->level == 1) {
            PangoAttrList *al = pango_attr_list_new();
            pango_attr_list_insert(al, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
            gtk_label_set_attributes(GTK_LABEL(l), al);
            pango_attr_list_unref(al);
        }
        gtk_widget_set_tooltip_text(l, hd->text);
        GtkWidget *row = gtk_list_box_row_new();
        gtk_container_add(GTK_CONTAINER(row), l);
        g_object_set_data(G_OBJECT(row), "line", GINT_TO_POINTER(hd->line));
        gtk_container_add(GTK_CONTAINER(d->outline), row);
        g_free(hd->text);
    }
    g_array_free(h, TRUE);
    gtk_widget_show_all(d->outline);
}

static VHead *md_vhead_for(Doc *d, int line) {
    VHead *best = NULL;
    for (guint i = 0; i < d->vheads->len; i++) {
        VHead *v = &g_array_index(d->vheads, VHead, i);
        if (v->line <= line) best = v;
    }
    return best;
}

/* scroll_to_mark aligns x too: the margin would go out of sight */
static gboolean md_hscroll_reset(gpointer u) {
    Doc *d = u;
    if (d->mview)
        gtk_adjustment_set_value(gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(d->mview)), 0);
    return G_SOURCE_REMOVE;
}

static void md_scroll_to(Doc *d, VHead *v) {
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(d->mview), v->mark, 0, TRUE, 0, 0);
    g_idle_add_full(G_PRIORITY_LOW, md_hscroll_reset, d, NULL);
}

static void on_outline_row(GtkListBox *lb, GtkListBoxRow *row, Doc *d) {
    (void)lb;
    int line = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "line"));
    if (d->viewing) {
        VHead *v = md_vhead_for(d, line);
        if (v) md_scroll_to(d, v);
        gtk_widget_grab_focus(d->mview);
    } else {
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(d->buf, &it, line);
        gtk_text_buffer_place_cursor(d->buf, &it);
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(d->view), gtk_text_buffer_get_insert(d->buf),
                                     0, TRUE, 0, 0);
        gtk_widget_grab_focus(d->view);
    }
}

/* ---- links and task boxes */

static void md_goto_slug(Doc *d, const char *slug) {
    for (guint i = 0; i < d->vheads->len; i++) {
        VHead *v = &g_array_index(d->vheads, VHead, i);
        if (!g_ascii_strcasecmp(v->slug, slug)) { md_scroll_to(d, v); return; }
    }
}

static void md_show(Doc *d, gboolean view);
static void open_file(GFile *f, int line, int col, gboolean ro);

/* An anchor in a doc just opened: once its view has a size */
typedef struct { Doc *d; gchar *slug; } Later;

static gboolean md_goto_later(gpointer u) {
    Later *l = u;
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb));
    for (int i = 0; i < n; i++)      /* the doc may be closed by now */
        if (doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), i)) == l->d && l->d->viewing)
            md_goto_slug(l->d, l->slug);
    g_free(l->slug);
    g_free(l);
    return G_SOURCE_REMOVE;
}

static void md_open_link(Doc *d, const char *url) {
    if (url[0] == '#') {
        md_goto_slug(d, url + 1);
        return;
    }
    GError *e = NULL;
    if (strstr(url, "://") || g_str_has_prefix(url, "mailto:")) {
        if (!gtk_show_uri_on_window(GTK_WINDOW(g_win), url, GDK_CURRENT_TIME, &e)) {
            status_msg(e->message);
            g_error_free(e);
        }
        return;
    }
    gchar *path = g_strdup(url), *anchor = strchr(path, '#');
    if (anchor) *anchor++ = 0;
    gchar *un = g_uri_unescape_string(path, NULL);
    GFile *f;
    if (g_path_is_absolute(un ? un : path)) f = g_file_new_for_path(un ? un : path);
    else {
        GFile *p = d->file ? g_file_get_parent(d->file) : g_file_new_for_path(g_get_current_dir());
        f = g_file_resolve_relative_path(p, un ? un : path);
        g_object_unref(p);
    }
    GFileInfo *fi = g_file_query_info(f, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_TYPE, G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if (!fi) {
        gchar *msg = g_strdup_printf(_("No such file: %s"), un ? un : path);
        status_msg(msg);
        g_free(msg);
    } else {
        const char *ct = g_file_info_get_content_type(fi);
        if (g_file_info_get_file_type(fi) != G_FILE_TYPE_DIRECTORY && ct
            && g_content_type_is_a(ct, "text/plain")) {
            open_file(f, 0, 0, FALSE);
            Doc *nd = cur();
            if (anchor && nd && nd->viewing) {
                Later *l = g_new(Later, 1);
                l->d = nd;
                l->slug = g_strdup(anchor);
                g_timeout_add(100, md_goto_later, l);
            }
        } else {
            gchar *uri = g_file_get_uri(f);
            if (!gtk_show_uri_on_window(GTK_WINDOW(g_win), uri, GDK_CURRENT_TIME, &e)) {
                status_msg(e->message);
                g_error_free(e);
            }
            g_free(uri);
        }
        g_object_unref(fi);
    }
    g_object_unref(f);
    g_free(un);
    g_free(path);
}

/* Check or uncheck the [ ] of a task on source line `line` */
static void md_task_toggle(Doc *d, int line) {
    if (d->readonly) {
        status_msg(_("Read only"));
        return;
    }
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_line(d->buf, &a, line);
    b = a;
    if (!gtk_text_iter_ends_line(&b)) gtk_text_iter_forward_to_line_end(&b);
    gchar *t = gtk_text_buffer_get_text(d->buf, &a, &b, FALSE);
    GMatchInfo *mi;
    GRegex *re = g_regex_new("^(\\s*>?\\s*([-*+]|\\d+[.)])\\s+\\[)([ xX])\\]", 0, 0, NULL);
    if (g_regex_match(re, t, 0, &mi)) {
        int s, e;
        g_match_info_fetch_pos(mi, 3, &s, &e);
        int off = g_utf8_pointer_to_offset(t, t + s);
        gboolean on = t[s] == ' ';
        gtk_text_buffer_begin_user_action(d->buf);
        gtk_text_buffer_get_iter_at_line_offset(d->buf, &a, line, off);
        b = a;
        gtk_text_iter_forward_char(&b);
        gtk_text_buffer_delete(d->buf, &a, &b);
        gtk_text_buffer_insert(d->buf, &a, on ? "x" : " ", 1);
        gtk_text_buffer_end_user_action(d->buf);
    }
    g_match_info_free(mi);
    g_regex_unref(re);
    g_free(t);
}

static gpointer md_data_at(Doc *d, int wx, int wy, const char *key) {
    int bx, by;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(d->mview), GTK_TEXT_WINDOW_WIDGET,
                                          wx, wy, &bx, &by);
    GtkTextIter it;
    if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(d->mview), &it, bx, by)) return NULL;
    GSList *tags = gtk_text_iter_get_tags(&it);
    gpointer r = NULL;
    for (GSList *l = tags; l && !r; l = l->next)
        r = g_object_get_data(l->data, key);
    g_slist_free(tags);
    return r;
}

static gboolean on_mview_release(GtkWidget *w, GdkEventButton *ev, Doc *d) {
    (void)w;
    if (ev->button != 1) return FALSE;
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->mview));
    if (gtk_text_buffer_get_has_selection(b)) return FALSE;
    const char *url = md_data_at(d, ev->x, ev->y, "url");
    if (url) {
        gchar *u = g_strdup(url);      /* a render may free the tag */
        md_open_link(d, u);
        g_free(u);
        return FALSE;
    }
    gpointer task = md_data_at(d, ev->x, ev->y, "task");
    if (task) md_task_toggle(d, GPOINTER_TO_INT(task) - 1);
    return FALSE;
}

static gboolean on_mview_motion(GtkWidget *w, GdkEventMotion *ev, Doc *d) {
    gboolean hand = md_data_at(d, ev->x, ev->y, "url") || md_data_at(d, ev->x, ev->y, "task");
    if (hand != d->mhand) {
        d->mhand = hand;
        GdkWindow *win = gtk_text_view_get_window(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_TEXT);
        GdkCursor *c = gdk_cursor_new_from_name(gdk_window_get_display(win), hand ? "pointer" : "text");
        gdk_window_set_cursor(win, c);
        if (c) g_object_unref(c);
    }
    return FALSE;
}

/* Rules follow the width of the view */
static void on_mview_size(GtkWidget *w, GdkRectangle *a, Doc *d) {
    (void)w;
    if (a->width == d->mwidth) return;
    d->mwidth = a->width;
    for (guint i = 0; i < d->mhrs->len; i++)
        gtk_widget_set_size_request(g_ptr_array_index(d->mhrs, i), MAX(a->width - 72, 100), 1);
}

static void on_mview_style(GtkWidget *w, Doc *d) {
    (void)w;
    md_recolor(d);
}

/* ---- the view and the mode switch */

static void md_ensure(Doc *d) {
    if (d->mview) return;
    d->mview = gtk_text_view_new();
    GtkTextView *tv = GTK_TEXT_VIEW(d->mview);
    gtk_text_view_set_editable(tv, FALSE);
    gtk_text_view_set_cursor_visible(tv, FALSE);
    gtk_text_view_set_wrap_mode(tv, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(tv, 24);
    gtk_text_view_set_right_margin(tv, 24);
    gtk_text_view_set_top_margin(tv, 12);
    gtk_text_view_set_bottom_margin(tv, 24);
    gtk_text_view_set_pixels_inside_wrap(tv, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(d->mview), "cocon-md");
    GtkTextBuffer *b = gtk_text_view_get_buffer(tv);
    md_tags_create(b);
    d->mt_search = gtk_text_buffer_create_tag(b, "search", NULL);
    GdkRGBA hl = { 1.0, 0.75, 0.0, 0.45 };
    g_object_set(d->mt_search, "background-rgba", &hl, NULL);
    gtk_widget_add_events(d->mview, GDK_POINTER_MOTION_MASK);
    g_signal_connect(d->mview, "button-release-event", G_CALLBACK(on_mview_release), d);
    g_signal_connect(d->mview, "motion-notify-event", G_CALLBACK(on_mview_motion), d);
    g_signal_connect(d->mview, "size-allocate", G_CALLBACK(on_mview_size), d);
    g_signal_connect(d->mview, "style-updated", G_CALLBACK(on_mview_style), d);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(sw), d->mview);
    gtk_widget_show_all(sw);
    gtk_stack_add_named(GTK_STACK(d->stack), sw, "view");
    md_recolor(d);
}

static void outline_ensure(Doc *d) {
    if (d->outline) return;
    d->outline = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(d->outline), TRUE);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(d->outline), GTK_SELECTION_NONE);
    g_signal_connect(d->outline, "row-activated", G_CALLBACK(on_outline_row), d);
    d->outline_sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(d->outline_sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(d->outline_sw, 200, -1);
    gtk_container_add(GTK_CONTAINER(d->outline_sw), d->outline);
    gtk_style_context_add_class(gtk_widget_get_style_context(d->outline_sw), "sidebar");
    gtk_paned_pack1(GTK_PANED(d->paned), d->outline_sw, FALSE, FALSE);
    gtk_widget_set_no_show_all(d->outline_sw, TRUE);
    gtk_widget_show(d->outline);
}

static void view_button_sync(void);

/* After a syntax or file change: outline shown for Markdown docs */
static void md_ui_update(Doc *d) {
    gboolean md = is_md(d);
    if (md) {
        outline_ensure(d);
        outline_fill(d);
    }
    if (d->outline_sw) gtk_widget_set_visible(d->outline_sw, md && s_outline);
    if (!md && d->viewing) md_show(d, FALSE);
    if (d == cur()) view_button_sync();
}

/* After a render the view has no height yet: once laid out (low
 * priority runs after the text view validation), back to the heading
 * that was on top, at the same distance. */
static gboolean md_keep_later(gpointer u) {
    Doc *d = u;
    d->mkeep_id = 0;
    GtkTextView *tv = GTK_TEXT_VIEW(d->mview);
    double y = d->mkeep_dy;
    for (guint i = 0; d->mkeep_slug && i < d->vheads->len; i++) {
        VHead *v = &g_array_index(d->vheads, VHead, i);
        if (strcmp(v->slug, d->mkeep_slug)) continue;
        GtkTextIter it;
        GdkRectangle loc;
        gtk_text_buffer_get_iter_at_mark(gtk_text_view_get_buffer(tv), &it, v->mark);
        gtk_text_view_get_iter_location(tv, &it, &loc);
        y += loc.y;
        break;
    }
    gtk_adjustment_set_value(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tv)), y);
    return G_SOURCE_REMOVE;
}

static void md_keep_place(Doc *d) {
    GtkTextView *tv = GTK_TEXT_VIEW(d->mview);
    GtkTextBuffer *b = gtk_text_view_get_buffer(tv);
    GdkRectangle r;
    GtkTextIter top;
    gtk_text_view_get_visible_rect(tv, &r);
    gtk_text_view_get_iter_at_location(tv, &top, r.x, r.y);
    int toff = gtk_text_iter_get_offset(&top);
    g_free(d->mkeep_slug);
    d->mkeep_slug = NULL;
    d->mkeep_dy = r.y;
    for (guint i = 0; i < d->vheads->len; i++) {
        VHead *v = &g_array_index(d->vheads, VHead, i);
        GtkTextIter m;
        GdkRectangle loc;
        gtk_text_buffer_get_iter_at_mark(b, &m, v->mark);
        if (gtk_text_iter_get_offset(&m) > toff) break;
        gtk_text_view_get_iter_location(tv, &m, &loc);
        g_free(d->mkeep_slug);
        d->mkeep_slug = g_strdup(v->slug);
        d->mkeep_dy = r.y - loc.y;
    }
}

static gboolean md_refresh(gpointer u) {
    Doc *d = u;
    d->md_idle = 0;
    outline_fill(d);
    if (d->viewing) {
        md_keep_place(d);
        md_render(d);
        if (d->mkeep_id) g_source_remove(d->mkeep_id);
        d->mkeep_id = g_idle_add_full(G_PRIORITY_LOW, md_keep_later, d, NULL);
        if (d == f_doc) { f_dirty = TRUE; if (!f_idle) f_idle = g_idle_add(find_refresh_idle, NULL); }
    }
    return G_SOURCE_REMOVE;
}

static void md_schedule(Doc *d) {
    if (!is_md(d) || !d->outline) return;
    if (d->md_idle) g_source_remove(d->md_idle);
    d->md_idle = g_timeout_add(d->viewing ? 150 : 600, md_refresh, d);
}

static void md_show(Doc *d, gboolean view) {
    if (view == d->viewing) return;
    if (view && !is_md(d)) {
        status_msg(_("The viewer is for Markdown files"));
        return;
    }
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(f_rev))) {
        find_clear_marks(f_doc);
        f_doc = NULL;
        f_dirty = TRUE;
        if (!f_idle) f_idle = g_idle_add(find_refresh_idle, NULL);
    }
    if (view) {
        md_ensure(d);
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_mark(d->buf, &it, gtk_text_buffer_get_insert(d->buf));
        int line = gtk_text_iter_get_line(&it);
        md_render(d);
        d->viewing = TRUE;
        gtk_stack_set_visible_child_name(GTK_STACK(d->stack), "view");
        VHead *v = line > 0 ? md_vhead_for(d, line) : NULL;
        if (v) md_scroll_to(d, v);
        gtk_widget_grab_focus(d->mview);
    } else {
        /* back to the source at the heading on top of the view */
        GdkRectangle r;
        gtk_text_view_get_visible_rect(GTK_TEXT_VIEW(d->mview), &r);
        GtkTextIter top;
        /* a heading in the first lines of the view counts as on top */
        gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(d->mview), &top, r.x, r.y + 60);
        int toff = gtk_text_iter_get_offset(&top), line = -1;
        GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->mview));
        for (guint i = 0; i < d->vheads->len && r.y > 0; i++) {
            VHead *v = &g_array_index(d->vheads, VHead, i);
            GtkTextIter m;
            gtk_text_buffer_get_iter_at_mark(b, &m, v->mark);
            if (gtk_text_iter_get_offset(&m) <= toff) line = v->line;
        }
        d->viewing = FALSE;
        gtk_stack_set_visible_child_name(GTK_STACK(d->stack), "source");
        if (line >= 0) {
            GtkTextIter it;
            gtk_text_buffer_get_iter_at_line(d->buf, &it, line);
            gtk_text_buffer_place_cursor(d->buf, &it);
            gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(d->view),
                gtk_text_buffer_get_insert(d->buf), 0, TRUE, 0, 0);
        }
        gtk_widget_grab_focus(d->view);
    }
    if (d == cur()) {
        view_button_sync();
        title_update();
        status_update();
    }
}

/* ---------- editing keys ---------- */

/* What Tab inserts: the syntax `tabgives` ("\t" for a Makefile), else
 * the settings */
static gchar *indent_unit(Doc *d) {
    if (d->syn && d->syn->tabgives && *d->syn->tabgives)
        return g_strdup(d->syn->tabgives);
    return s_spaces ? g_strnfill(s_tabw, ' ') : g_strdup("\t");
}

/* Tab / Shift+Tab on the lines of the selection */
static void block_indent(Doc *d, gboolean out) {
    GtkTextIter s, e;
    gtk_text_buffer_get_selection_bounds(d->buf, &s, &e);
    int first = gtk_text_iter_get_line(&s), last = gtk_text_iter_get_line(&e);
    if (last > first && gtk_text_iter_starts_line(&e)) last--;
    gchar *unit = indent_unit(d);
    gtk_text_buffer_begin_user_action(d->buf);
    for (int l = first; l <= last; l++) {
        GtkTextIter a, b;
        gtk_text_buffer_get_iter_at_line(d->buf, &a, l);
        if (!out) {
            if (!gtk_text_iter_ends_line(&a))
                gtk_text_buffer_insert(d->buf, &a, unit, -1);
            continue;
        }
        b = a;
        if (gtk_text_iter_get_char(&b) == '\t')
            gtk_text_iter_forward_char(&b);
        else
            for (int k = 0; k < s_tabw && gtk_text_iter_get_char(&b) == ' '; k++)
                gtk_text_iter_forward_char(&b);
        gtk_text_buffer_delete(d->buf, &a, &b);
    }
    gtk_text_buffer_end_user_action(d->buf);
    g_free(unit);
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_line(d->buf, &a, first);
    gtk_text_buffer_get_iter_at_line(d->buf, &b, last);
    if (!gtk_text_iter_ends_line(&b)) gtk_text_iter_forward_to_line_end(&b);
    gtk_text_buffer_select_range(d->buf, &b, &a);
}

static gboolean on_view_key(GtkWidget *w, GdkEventKey *ev, Doc *d) {
    (void)w;
    if (d->readonly) return FALSE;
    GdkModifierType mods = ev->state & gtk_accelerator_get_default_mod_mask();
    GtkTextIter s, e;

    if ((ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) && !mods) {
        /* auto-indent: the new line starts like the current one */
        gtk_text_buffer_begin_user_action(d->buf);
        gtk_text_buffer_delete_selection(d->buf, TRUE, TRUE);
        gtk_text_buffer_get_iter_at_mark(d->buf, &e, gtk_text_buffer_get_insert(d->buf));
        s = e;
        gtk_text_iter_set_line_offset(&s, 0);
        GString *ind = g_string_new("\n");
        GtkTextIter i = s;
        while (gtk_text_iter_compare(&i, &e) < 0
               && (gtk_text_iter_get_char(&i) == ' ' || gtk_text_iter_get_char(&i) == '\t')) {
            g_string_append_unichar(ind, gtk_text_iter_get_char(&i));
            gtk_text_iter_forward_char(&i);
        }
        gtk_text_buffer_insert(d->buf, &e, ind->str, ind->len);
        gtk_text_buffer_end_user_action(d->buf);
        g_string_free(ind, TRUE);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(d->view),
            gtk_text_buffer_get_insert(d->buf));
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_ISO_Left_Tab || (ev->keyval == GDK_KEY_Tab && mods == GDK_SHIFT_MASK)) {
        block_indent(d, TRUE);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Tab && !mods) {
        if (gtk_text_buffer_get_selection_bounds(d->buf, &s, &e)
            && gtk_text_iter_get_line(&s) != gtk_text_iter_get_line(&e)) {
            block_indent(d, FALSE);
            return TRUE;
        }
        if (d->syn && d->syn->tabgives && *d->syn->tabgives) {
            gtk_text_buffer_begin_user_action(d->buf);
            gtk_text_buffer_delete_selection(d->buf, TRUE, TRUE);
            gtk_text_buffer_insert_at_cursor(d->buf, d->syn->tabgives, -1);
            gtk_text_buffer_end_user_action(d->buf);
            return TRUE;
        }
        if (s_spaces) {
            gtk_text_buffer_begin_user_action(d->buf);
            gtk_text_buffer_delete_selection(d->buf, TRUE, TRUE);
            gtk_text_buffer_get_iter_at_mark(d->buf, &s, gtk_text_buffer_get_insert(d->buf));
            /* up to the next tab stop, tabs before counted as stops */
            GtkTextIter i = s;
            gtk_text_iter_set_line_offset(&i, 0);
            int col = 0;
            while (gtk_text_iter_compare(&i, &s) < 0) {
                col = gtk_text_iter_get_char(&i) == '\t' ? (col / s_tabw + 1) * s_tabw : col + 1;
                gtk_text_iter_forward_char(&i);
            }
            gchar *sp = g_strnfill(s_tabw - col % s_tabw, ' ');
            gtk_text_buffer_insert(d->buf, &s, sp, -1);
            g_free(sp);
            gtk_text_buffer_end_user_action(d->buf);
            return TRUE;
        }
    }
    return FALSE;
}

/* ---------- open, save, close ---------- */

static void doc_info_hide(Doc *d) {
    if (d->info) gtk_widget_destroy(d->info);
    d->info = NULL;
    d->info_kind = INFO_NONE;
}

static void on_info_response(GtkInfoBar *ib, int resp, Doc *d) {
    (void)ib;
    if (resp == 1 && d->file) {
        gchar *path = g_file_get_path(d->file);
        char *argv[] = { "cocon-su", "cocon-edit", path, NULL };
        GError *e = NULL;
        if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
            error_dialog(_("Could not start cocon-su"), e->message);
            g_error_free(e);
        }
        g_free(path);
    }
    doc_info_hide(d);
}

static void doc_info_readonly(Doc *d) {
    doc_info_hide(d);
    d->info = gtk_info_bar_new();
    gtk_info_bar_set_message_type(GTK_INFO_BAR(d->info), GTK_MESSAGE_INFO);
    GtkWidget *l = gtk_label_new(_("You cannot change this file, it is opened read only."));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(d->info))), l);
    if (can_root())
        gtk_info_bar_add_button(GTK_INFO_BAR(d->info), _("Edit as _Root"), 1);
    gtk_info_bar_set_show_close_button(GTK_INFO_BAR(d->info), TRUE);
    g_signal_connect(d->info, "response", G_CALLBACK(on_info_response), d);
    gtk_box_pack_start(GTK_BOX(d->page), d->info, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(d->page), d->info, 0);
    gtk_widget_show_all(d->info);
}

static void doc_set_readonly(Doc *d, gboolean ro) {
    d->readonly = ro;
    gtk_text_view_set_editable(GTK_TEXT_VIEW(d->view), !ro);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(d->view), TRUE);
}

static void follow_start(Doc *d);

/* Lowest "Untitled N" not shown by an open tab: numbers come back when
 * tabs close, so they stay small over a long session. */
static int untitled_next(void) {
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb));
    for (int u = 1;; u++) {
        int used = 0;
        for (int i = 0; i < n && !used; i++) {
            Doc *o = doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), i));
            used = o && !o->file && o->untitled == u;
        }
        if (!used) return u;
    }
}

static void doc_set_file(Doc *d, GFile *f) {
    if (d->file) g_object_unref(d->file);
    d->file = f ? g_object_ref(f) : NULL;
    follow_start(d);
    g_free(d->name);
    d->name = f ? g_file_get_basename(f)
                : d->untitled > 1 ? g_strdup_printf(_("Untitled %d"), d->untitled)
                                  : g_strdup(_("Untitled"));
    label_update(d);
}

/* Read f into d. FALSE with *err set on failure. */
/* Bytes of a file to buffer text: UTF-8 or ISO-8859-1, LF or CRLF (sets
 * d->latin1 and d->crlf). Takes *data, FALSE with *err set on failure. */
static gboolean doc_decode(Doc *d, gchar **pdata, gsize *plen, GError **err) {
    gchar *data = *pdata;
    gsize len = *plen;
    *pdata = NULL;
    if (memchr(data, 0, len)) {
        g_free(data);
        g_set_error_literal(err, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
            _("This is not a text file."));
        return FALSE;
    }
    d->latin1 = FALSE;
    if (!g_utf8_validate(data, len, NULL)) {
        gsize n;
        gchar *u = g_convert(data, len, "UTF-8", "ISO-8859-1", NULL, &n, err);
        g_free(data);
        if (!u) return FALSE;
        data = u;
        len = n;
        d->latin1 = TRUE;
    }
    /* line ends: CRLF when the first line ends so, \r\n -> \n */
    char *nl = memchr(data, '\n', len);
    d->crlf = nl && nl > data && nl[-1] == '\r';
    if (d->crlf) {
        gsize o = 0;
        for (gsize i = 0; i < len; i++)
            if (!(data[i] == '\r' && i + 1 < len && data[i + 1] == '\n'))
                data[o++] = data[i];
        len = o;
        data[len] = 0;
    }
    *pdata = data;
    *plen = len;
    return TRUE;
}

static gboolean doc_load(Doc *d, GFile *f, GError **err) {
    gchar *data;
    gsize len;
    if (!g_file_load_contents(f, NULL, &data, &len, NULL, err))
        return FALSE;
    gchar *sum = g_compute_checksum_for_data(G_CHECKSUM_MD5, (guchar *)data, len);
    if (!doc_decode(d, &data, &len, err)) {
        g_free(sum);
        return FALSE;
    }
    g_free(d->disk_sum);
    d->disk_sum = sum;
    d->quiet = TRUE;
    gtk_text_buffer_set_text(d->buf, data, len);
    d->quiet = FALSE;
    g_free(data);
    undo_reset(d);
    GtkTextIter s;
    gtk_text_buffer_get_start_iter(d->buf, &s);
    gtk_text_buffer_place_cursor(d->buf, &s);
    gtk_text_buffer_set_modified(d->buf, FALSE);
    return TRUE;
}

static gboolean doc_write(Doc *d, GFile *f) {
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gchar *text = gtk_text_buffer_get_slice(d->buf, &s, &e, TRUE);
    gsize len = strlen(text);
    if (d->crlf) {
        GString *g = g_string_sized_new(len + len / 20);
        for (gchar *p = text; *p; p++) {
            if (*p == '\n') g_string_append_c(g, '\r');
            g_string_append_c(g, *p);
        }
        g_free(text);
        len = g->len;
        text = g_string_free(g, FALSE);
    }
    if (d->latin1) {
        gsize n;
        gchar *l = g_convert(text, len, "ISO-8859-1", "UTF-8", NULL, &n, NULL);
        if (l) {
            g_free(text);
            text = l;
            len = n;
        } else {
            d->latin1 = FALSE;      /* a char ISO-8859-1 lacks: UTF-8 now */
            status_msg(_("Saved as UTF-8: the text does not fit in ISO-8859-1"));
        }
    }
    GError *err = NULL;
    gboolean ok = g_file_replace_contents(f, text, len, NULL, FALSE,
        G_FILE_CREATE_NONE, NULL, NULL, &err);
    if (ok) {           /* our own write must not look like a change on disk */
        g_free(d->disk_sum);
        d->disk_sum = g_compute_checksum_for_data(G_CHECKSUM_MD5, (guchar *)text, len);
        d->gone = FALSE;
        if (d->info_kind != INFO_NONE) doc_info_hide(d);
    }
    g_free(text);
    if (!ok) {
        gchar *n = g_file_get_parse_name(f);
        gchar *what = g_strdup_printf(_("Could not save %s"), n);
        error_dialog(what, err->message);
        g_free(what);
        g_free(n);
        g_error_free(err);
        return FALSE;
    }
    d->saved = d->undo->len;
    gtk_text_buffer_set_modified(d->buf, FALSE);
    return TRUE;
}

static GFile *ask_file(const char *title, GFile *current, gboolean save) {
    GtkWidget *dl = gtk_file_chooser_dialog_new(title, GTK_WINDOW(g_win),
        save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        save ? _("_Save") : _("_Open"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dl), GTK_RESPONSE_ACCEPT);
    if (save) {
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dl), TRUE);
        if (current)
            gtk_file_chooser_set_file(GTK_FILE_CHOOSER(dl), current, NULL);
        else
            gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dl), _("Untitled"));
    } else if (current) {
        GFile *p = g_file_get_parent(current);
        if (p) {
            gtk_file_chooser_set_current_folder_file(GTK_FILE_CHOOSER(dl), p, NULL);
            g_object_unref(p);
        }
    }
    GFile *f = NULL;
    if (gtk_dialog_run(GTK_DIALOG(dl)) == GTK_RESPONSE_ACCEPT)
        f = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dl));
    gtk_widget_destroy(dl);
    return f;
}

static gboolean doc_save(Doc *d, gboolean as) {
    if (!as && d->file && !d->readonly)
        return doc_write(d, d->file) ? (status_msg(_("Saved")), TRUE) : FALSE;
    GFile *f = ask_file(_("Save As"), d->file, TRUE);
    if (!f) return FALSE;
    gboolean ok = doc_write(d, f);
    if (ok) {
        doc_set_file(d, f);
        doc_set_readonly(d, FALSE);
        doc_info_hide(d);
        recent_add(f);
        if (!d->syn) doc_detect_syntax(d);
        status_msg(_("Saved"));
    }
    g_object_unref(f);
    title_update();
    return ok;
}

/* ---------- follow the file ---------- */

/* An agent or a build changes an open file: an unmodified tab reloads
 * in place, through a line diff, so the cursor, the scroll and the
 * highlight state of the untouched lines stay. The reload is one undo
 * step. Changed lines get an amber background for a few seconds and a
 * mark in the gutter until the next change. */

typedef struct { int i0, i1, j0, j1; } Hunk;    /* old [i0,i1) -> new [j0,j1) */

/* Lines of a and b that differ, as hunks in order: common head and
 * tail, then a longest common subsequence of the middle when it is
 * small enough, else the whole middle as one hunk. */
static GArray *line_diff(char **a, int na, char **b, int nb) {
    GArray *h = g_array_new(FALSE, FALSE, sizeof(Hunk));
    int p = 0, s = 0;
    while (p < na && p < nb && !strcmp(a[p], b[p])) p++;
    while (s < na - p && s < nb - p && !strcmp(a[na - 1 - s], b[nb - 1 - s])) s++;
    int n = na - p - s, m = nb - p - s;
    if (!n && !m) return h;
    if (!n || !m || (gint64)n * m > 4000000) {
        Hunk k = { p, p + n, p, p + m };
        g_array_append_val(h, k);
        return h;
    }
    /* LCS of the middle; n * m <= 4M so it is at most 2000: guint16 */
    guint *ha = g_new(guint, n), *hb = g_new(guint, m);
    for (int i = 0; i < n; i++) ha[i] = g_str_hash(a[p + i]);
    for (int j = 0; j < m; j++) hb[j] = g_str_hash(b[p + j]);
    #define EQ(i, j) (ha[i] == hb[j] && !strcmp(a[p + (i)], b[p + (j)]))
    int w = m + 1;
    guint16 *dp = g_new0(guint16, (gsize)(n + 1) * w);
    for (int i = n - 1; i >= 0; i--)
        for (int j = m - 1; j >= 0; j--)
            dp[i * w + j] = EQ(i, j) ? dp[(i + 1) * w + j + 1] + 1
                : MAX(dp[(i + 1) * w + j], dp[i * w + j + 1]);
    int i = 0, j = 0;
    Hunk k = { -1, 0, 0, 0 };
    while (i < n || j < m) {
        if (i < n && j < m && EQ(i, j)) {
            if (k.i0 >= 0) { g_array_append_val(h, k); k.i0 = -1; }
            i++, j++;
            continue;
        }
        if (k.i0 < 0) { k.i0 = k.i1 = p + i; k.j0 = k.j1 = p + j; }
        if (j >= m || (i < n && dp[(i + 1) * w + j] >= dp[i * w + j + 1])) k.i1 = p + ++i;
        else k.j1 = p + ++j;
    }
    if (k.i0 >= 0) g_array_append_val(h, k);
    #undef EQ
    g_free(dp);
    g_free(ha);
    g_free(hb);
    return h;
}

static gboolean chg_fade(gpointer u) {
    Doc *d = u;
    GtkTextIter s, e;
    d->chg_id = 0;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gtk_text_buffer_remove_tag(d->buf, d->t_chg, &s, &e);
    return G_SOURCE_REMOVE;
}

/* the amber background fades once the change has been on screen */
static void chg_fade_start(Doc *d) {
    if (!d || !d->chg_wait) return;
    d->chg_wait = FALSE;
    if (d->chg_id) g_source_remove(d->chg_id);
    d->chg_id = g_timeout_add_seconds(3, chg_fade, d);
}

/* "" is one empty line, not none as g_strsplit says */
static char **split_lines(const char *t) {
    if (*t) return g_strsplit(t, "\n", -1);
    char **v = g_new0(char *, 2);
    v[0] = g_strdup("");
    return v;
}

/* Make the buffer hold text (decoded), with the fewest line changes,
 * one undo step, changed lines amber. disk: text is the file now. */
static void text_apply(Doc *d, const gchar *text, gboolean disk) {
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gchar *old = gtk_text_buffer_get_slice(d->buf, &s, &e, TRUE);
    char **a = split_lines(old), **b = split_lines(text);
    g_free(old);
    int na = g_strv_length(a), nb = g_strv_length(b);
    GArray *hs = line_diff(a, na, b, nb);

    gtk_text_buffer_remove_tag(d->buf, d->t_chg, &s, &e);
    gtk_text_buffer_remove_tag(d->buf, d->t_mark, &s, &e);
    gtk_text_buffer_begin_user_action(d->buf);
    for (int k = hs->len - 1; k >= 0; k--) {    /* bottom up: line numbers hold */
        Hunk *h = &g_array_index(hs, Hunk, k);
        GString *ins = g_string_new(NULL);
        for (int j = h->j0; j < h->j1; j++) {
            if (h->i1 == na && j > h->j0) g_string_append_c(ins, '\n');
            g_string_append(ins, b[j]);
            if (h->i1 < na) g_string_append_c(ins, '\n');
        }
        if (h->i1 < na) {                       /* lines ending with \n */
            gtk_text_buffer_get_iter_at_line(d->buf, &s, h->i0);
            gtk_text_buffer_get_iter_at_line(d->buf, &e, h->i1);
        } else if (h->j0 == h->j1) {            /* the tail goes: and its \n */
            gtk_text_buffer_get_iter_at_line(d->buf, &s, h->i0 - 1);
            if (!gtk_text_iter_ends_line(&s)) gtk_text_iter_forward_to_line_end(&s);
            gtk_text_buffer_get_end_iter(d->buf, &e);
        } else if (h->i0 == h->i1) {            /* lines added at the end */
            gtk_text_buffer_get_end_iter(d->buf, &s);
            e = s;
            g_string_prepend_c(ins, '\n');
        } else {                                /* the tail changes */
            gtk_text_buffer_get_iter_at_line(d->buf, &s, h->i0);
            gtk_text_buffer_get_end_iter(d->buf, &e);
        }
        if (!gtk_text_iter_equal(&s, &e)) gtk_text_buffer_delete(d->buf, &s, &e);
        if (ins->len) gtk_text_buffer_insert(d->buf, &s, ins->str, ins->len);
        g_string_free(ins, TRUE);
    }
    gtk_text_buffer_end_user_action(d->buf);

    /* mark the new lines, or the line where some went */
    for (guint k = 0; k < hs->len; k++) {
        Hunk *h = &g_array_index(hs, Hunk, k);
        int l0 = MIN(h->j0, nb - 1), l1 = MAX(h->j1, l0 + 1);
        gtk_text_buffer_get_iter_at_line(d->buf, &s, l0);
        gtk_text_buffer_get_iter_at_line(d->buf, &e, l1 - 1);
        if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
        gtk_text_iter_forward_char(&e);
        gtk_text_buffer_apply_tag(d->buf, d->t_chg, &s, &e);
        gtk_text_buffer_apply_tag(d->buf, d->t_mark, &s, &e);
    }
    g_array_free(hs, TRUE);
    g_strfreev(a);
    g_strfreev(b);
    if (disk) {
        d->saved = d->undo->len;
        gtk_text_buffer_set_modified(d->buf, FALSE);
    }
    d->chg_wait = TRUE;
    if (d == cur() && gtk_window_is_active(GTK_WINDOW(g_win))) chg_fade_start(d);
    GdkWindow *gw = gtk_text_view_get_window(GTK_TEXT_VIEW(d->view), GTK_TEXT_WINDOW_LEFT);
    if (gw) gdk_window_invalidate_rect(gw, NULL, FALSE);
}

static void follow_check(Doc *d, gboolean force);

static void on_follow_response(GtkInfoBar *ib, int resp, Doc *d) {
    (void)ib;
    doc_info_hide(d);
    if (resp == 2) follow_check(d, TRUE);
}

static void doc_info_follow(Doc *d, int kind) {
    doc_info_hide(d);
    d->info = gtk_info_bar_new();
    d->info_kind = kind;
    gtk_info_bar_set_message_type(GTK_INFO_BAR(d->info), GTK_MESSAGE_WARNING);
    GtkWidget *l = gtk_label_new(kind == INFO_GONE
        ? _("This file was deleted or moved. Save to keep it.")
        : _("This file changed on disk, and your changes are not saved."));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(d->info))), l);
    if (kind == INFO_CHANGED) {
        gtk_info_bar_add_button(GTK_INFO_BAR(d->info), _("_Reload"), 2);
        gtk_info_bar_add_button(GTK_INFO_BAR(d->info), _("_Keep Mine"), 1);
    } else
        gtk_info_bar_set_show_close_button(GTK_INFO_BAR(d->info), TRUE);
    g_signal_connect(d->info, "response", G_CALLBACK(on_follow_response), d);
    gtk_box_pack_start(GTK_BOX(d->page), d->info, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(d->page), d->info, 0);
    gtk_widget_show_all(d->info);
}

/* Compare the file with what we know of it. force: reload even over
 * unsaved changes (the Reload button). */
static void follow_check(Doc *d, gboolean force) {
    gchar *data;
    gsize len;
    GError *err = NULL;
    if (!d->file) return;
    if (!g_file_load_contents(d->file, NULL, &data, &len, NULL, &err)) {
        if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) && !d->gone) {
            d->gone = TRUE;
            d->saved = -1;
            gtk_text_buffer_set_modified(d->buf, TRUE);
            doc_info_follow(d, INFO_GONE);
        }
        g_error_free(err);
        return;
    }
    if (d->gone) {                  /* back: a new file under the same name */
        d->gone = FALSE;
        if (d->info_kind == INFO_GONE) doc_info_hide(d);
    }
    gchar *sum = g_compute_checksum_for_data(G_CHECKSUM_MD5, (guchar *)data, len);
    if (!force && !g_strcmp0(sum, d->disk_sum)) {
        g_free(sum);
        g_free(data);
        return;
    }
    if (!force && gtk_text_buffer_get_modified(d->buf)) {
        g_free(d->disk_sum);        /* ask once for this content */
        d->disk_sum = sum;
        g_free(data);
        doc_info_follow(d, INFO_CHANGED);
        return;
    }
    gboolean latin1 = d->latin1, crlf = d->crlf;
    if (!doc_decode(d, &data, &len, &err)) {    /* not text any more: leave it */
        d->latin1 = latin1;
        d->crlf = crlf;
        g_error_free(err);
        g_free(sum);
        return;
    }
    g_free(d->disk_sum);
    d->disk_sum = sum;
    if (d->info_kind == INFO_CHANGED) doc_info_hide(d);
    text_apply(d, data, TRUE);
    g_free(data);
    if (d == cur()) {
        status_msg(_("Reloaded: the file changed on disk"));
        title_update();
    }
}

/* On screen: the current tab of a window neither iconified nor
 * withdrawn (another desktop) */
static gboolean doc_shown(Doc *d) {
    GdkWindow *w = g_win ? gtk_widget_get_window(g_win) : NULL;
    return w && d == cur() && gtk_widget_get_mapped(g_win)
        && !(gdk_window_get_state(w) & (GDK_WINDOW_STATE_ICONIFIED | GDK_WINDOW_STATE_WITHDRAWN));
}

/* A tab not on screen does not reload, recolor and render for nobody:
 * it looks at the disk when it is shown again. */
static void follow_due_check(Doc *d) {
    if (d && d->follow_due && doc_shown(d)) {
        d->follow_due = FALSE;
        d->follow_last = g_get_monotonic_time();
        follow_check(d, FALSE);
    }
}

static gboolean follow_later(gpointer u) {
    Doc *d = u;
    d->follow_id = 0;
    d->follow_due = TRUE;
    follow_due_check(d);
    return G_SOURCE_REMOVE;
}

#define FOLLOW_QUIET    200     /* ms without event before a look */
#define FOLLOW_BURST    800     /* ms: an endless burst still gets a look */
#define FOLLOW_MIN_GAP  1000    /* ms between two looks: an agent writing
                                 * all the time costs one reload a second */

/* a writer sends several events: look once it is quiet */
static void on_file_changed(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent ev, Doc *d) {
    (void)m; (void)f; (void)o;
    if (ev == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED || ev == G_FILE_MONITOR_EVENT_PRE_UNMOUNT
        || ev == G_FILE_MONITOR_EVENT_UNMOUNTED)
        return;
    gint64 now = g_get_monotonic_time();
    if (d->follow_id) {
        if (now - d->follow_t0 > FOLLOW_BURST * 1000) return;
        g_source_remove(d->follow_id);
    } else
        d->follow_t0 = now;
    gint64 wait = FOLLOW_QUIET, gap = (now - d->follow_last) / 1000;
    if (gap < FOLLOW_MIN_GAP) wait = MAX(wait, FOLLOW_MIN_GAP - gap);
    d->follow_id = g_timeout_add(wait, follow_later, d);
}

static void follow_start(Doc *d) {
    if (d->mon) {
        g_signal_handlers_disconnect_by_data(d->mon, d);
        g_file_monitor_cancel(d->mon);
        g_object_unref(d->mon);
        d->mon = NULL;
    }
    if (!d->file) return;
    d->mon = g_file_monitor_file(d->file, G_FILE_MONITOR_NONE, NULL, NULL);
    if (d->mon) g_signal_connect(d->mon, "changed", G_CALLBACK(on_file_changed), d);
}

static void run_forget(Doc *d);

static void doc_free(Doc *d) {
    run_forget(d);
    if (f_doc == d) { f_doc = NULL; f_dirty = TRUE; }
    if (d->pending) step_free(d->pending);
    if (d->hl_idle) g_source_remove(d->hl_idle);
    if (d->md_idle) g_source_remove(d->md_idle);
    if (d->mkeep_id) g_source_remove(d->mkeep_id);
    g_free(d->mkeep_slug);
    for (guint i = 0; i < d->vheads->len; i++)
        g_free(g_array_index(d->vheads, VHead, i).slug);
    g_array_free(d->vheads, TRUE);
    g_ptr_array_free(d->manon, TRUE);
    g_ptr_array_free(d->mhrs, TRUE);
    g_ptr_array_free(d->stags, TRUE);
    g_array_free(d->st, TRUE);
    g_ptr_array_free(d->undo, TRUE);
    g_ptr_array_free(d->redo, TRUE);
    if (d->file) g_object_unref(d->file);
    if (d->mon) {
        g_signal_handlers_disconnect_by_data(d->mon, d);
        g_file_monitor_cancel(d->mon);
        g_object_unref(d->mon);
    }
    if (d->follow_id) g_source_remove(d->follow_id);
    if (d->chg_id) g_source_remove(d->chg_id);
    g_free(d->disk_sum);
    g_free(d->name);
    g_free(d);
}

static gboolean doc_is_blank(Doc *d) {
    return d && !d->file && !gtk_text_buffer_get_modified(d->buf)
        && gtk_text_buffer_get_char_count(d->buf) == 0;
}

/* Ask to save a modified doc. FALSE = keep it open. */
static gboolean doc_can_close(Doc *d) {
    if (!gtk_text_buffer_get_modified(d->buf)) return TRUE;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(g_nb),
        gtk_notebook_page_num(GTK_NOTEBOOK(g_nb), d->page));
    GtkWidget *dl = gtk_message_dialog_new(GTK_WINDOW(g_win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        _("Save the changes to “%s” before closing?"), d->name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dl), "%s",
        _("Your changes are lost if you do not save them."));
    gtk_dialog_add_buttons(GTK_DIALOG(dl),
        _("Close _without Saving"), GTK_RESPONSE_NO,
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_Save"), GTK_RESPONSE_YES, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dl), GTK_RESPONSE_YES);
    int r = gtk_dialog_run(GTK_DIALOG(dl));
    gtk_widget_destroy(dl);
    if (r == GTK_RESPONSE_YES) return doc_save(d, FALSE);
    return r == GTK_RESPONSE_NO;
}

static Doc *doc_new(void);

static void doc_close(Doc *d, gboolean keep_one) {
    if (!doc_can_close(d)) return;
    int n = gtk_notebook_page_num(GTK_NOTEBOOK(g_nb), d->page);
    gtk_notebook_remove_page(GTK_NOTEBOOK(g_nb), n);
    doc_free(d);
    if (keep_one && gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb)) == 0)
        doc_new();
}

static gboolean goto_later(gpointer view) {
    GtkTextView *v = view;
    gtk_text_view_scroll_to_mark(v, gtk_text_buffer_get_insert(gtk_text_view_get_buffer(v)),
        0, TRUE, 0, 0.3);
    return G_SOURCE_REMOVE;
}

static void goto_line(Doc *d, int line, int col) {
    GtkTextIter it;
    int n = gtk_text_buffer_get_line_count(d->buf);
    line = CLAMP(line, 1, n);
    gtk_text_buffer_get_iter_at_line(d->buf, &it, line - 1);
    int chars = gtk_text_iter_get_chars_in_line(&it);
    if (!gtk_text_iter_ends_line(&it) || chars > 0) {
        int max = gtk_text_iter_ends_line(&it) ? 0 : chars;
        if (line < n) max--;        /* the newline is not a column */
        if (col > 1) gtk_text_iter_set_line_offset(&it, MIN(col - 1, MAX(max, 0)));
    }
    gtk_text_buffer_place_cursor(d->buf, &it);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(d->view),
        gtk_text_buffer_get_insert(d->buf), 0, TRUE, 0, 0.3);
    /* a view opened just now has no size yet: scroll again once laid out */
    if (!gtk_widget_get_mapped(d->view))
        g_idle_add_full(G_PRIORITY_LOW, goto_later, g_object_ref(d->view), g_object_unref);
}

static Doc *doc_find(GFile *f) {
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb));
    for (int i = 0; i < n; i++) {
        Doc *d = doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), i));
        if (d->file && g_file_equal(d->file, f)) return d;
    }
    return NULL;
}

static void doc_show(Doc *d) {
    gtk_notebook_set_current_page(GTK_NOTEBOOK(g_nb),
        gtk_notebook_page_num(GTK_NOTEBOOK(g_nb), d->page));
    gtk_widget_grab_focus(d->view);
}

/* Open f in a tab (or the tab that has it), at line:col when line > 0. */
static void open_file(GFile *f, int line, int col, gboolean ro) {
    Doc *d = doc_find(f);
    if (d) {
        doc_show(d);
        if (line > 0) goto_line(d, line, col);
        return;
    }
    if (g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, NULL) == G_FILE_TYPE_DIRECTORY) {
        gchar *n = g_file_get_parse_name(f);
        gchar *what = g_strdup_printf(_("Could not open %s"), n);
        error_dialog(what, _("This is a folder."));
        g_free(what);
        g_free(n);
        return;
    }
    Doc *blank = cur();
    if (!doc_is_blank(blank)) blank = NULL;

    gboolean exists = g_file_query_exists(f, NULL);
    GError *err = NULL;
    d = doc_new();
    if (exists && !doc_load(d, f, &err)) {
        gchar *n = g_file_get_parse_name(f);
        gchar *what = g_strdup_printf(_("Could not open %s"), n);
        error_dialog(what, err->message);
        g_free(what);
        g_free(n);
        g_error_free(err);
        doc_close(d, TRUE);
        return;
    }
    doc_set_file(d, f);
    doc_detect_syntax(d);
    /* not writable: read only, offer root */
    gboolean writable = TRUE;
    GFileInfo *fi = g_file_query_info(f, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE,
        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if (exists && fi)
        writable = g_file_info_get_attribute_boolean(fi, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE);
    if (fi) g_object_unref(fi);
    if (!exists) {
        GFile *p = g_file_get_parent(f);
        gchar *pp = p ? g_file_get_path(p) : NULL;
        writable = pp && access(pp, W_OK) == 0;
        g_free(pp);
        if (p) g_object_unref(p);
    }
    if (ro || !writable) doc_set_readonly(d, TRUE);
    if (!writable && !g_help) doc_info_readonly(d);
    if (exists && !g_help) recent_add(f);
    if (blank) doc_close(blank, FALSE);
    doc_show(d);
    if (line > 0) goto_line(d, line, col);
    else if (is_md(d) && (s_mdview || g_view_arg || g_help)) md_show(d, TRUE);
    title_update();
    status_update();
    if (dbg()) {
        gchar *n = g_file_get_parse_name(f);
        g_printerr("cocon-edit: open %s%s%s%s\n", n, d->latin1 ? " latin1" : "",
            d->crlf ? " crlf" : "", d->readonly ? " ro" : "");
        g_free(n);
    }
}

/* ---------- the doc widget ---------- */

static void on_modified_changed(GtkTextBuffer *b, Doc *d) {
    (void)b;
    label_update(d);
    if (d == cur()) title_update();
}

static void on_changed(GtkTextBuffer *b, Doc *d) {
    (void)b;
    md_schedule(d);
    gutter_update(d);
    current_line_update(d);
    if (d == f_doc) {
        f_dirty = TRUE;
        if (!f_idle) f_idle = g_idle_add(find_refresh_idle, NULL);
    }
    if (d == cur()) status_update();
}

static void on_mark_set(GtkTextBuffer *b, GtkTextIter *it, GtkTextMark *m, Doc *d) {
    (void)it;
    if (m != gtk_text_buffer_get_insert(b) && m != gtk_text_buffer_get_selection_bound(b))
        return;
    current_line_update(d);
    if (s_lnum) {
        GdkWindow *w = gtk_text_view_get_window(GTK_TEXT_VIEW(d->view), GTK_TEXT_WINDOW_LEFT);
        if (w) gdk_window_invalidate_rect(w, NULL, FALSE);
    }
    if (d == cur()) {
        status_update();
        if (d == f_doc && !f_dirty) find_count_update(d);
    }
}

static void on_toggle_overwrite(GtkTextView *v, Doc *d) {
    (void)v; (void)d;
    status_update();
}

static void act(const char *name);

static void on_undo_item(GtkMenuItem *mi, gpointer u) {
    (void)mi;
    act(u);
}

/* Undo / Redo on top of the view's context menu */
static void on_populate_popup(GtkTextView *v, GtkWidget *menu, Doc *d) {
    (void)v;
    if (!GTK_IS_MENU(menu) || d->readonly) return;
    gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget *r = gtk_menu_item_new_with_mnemonic(_("_Redo"));
    gtk_widget_set_sensitive(r, d->redo->len > 0);
    g_signal_connect(r, "activate", G_CALLBACK(on_undo_item), "redo");
    gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), r);
    GtkWidget *un = gtk_menu_item_new_with_mnemonic(_("_Undo"));
    gtk_widget_set_sensitive(un, d->undo->len > 0);
    g_signal_connect(un, "activate", G_CALLBACK(on_undo_item), "undo");
    gtk_menu_shell_prepend(GTK_MENU_SHELL(menu), un);
    gtk_widget_show_all(menu);
}

/* Files dropped on the text: open them instead of inserting their URIs */
static void on_drag_received(GtkWidget *w, GdkDragContext *ctx, int x, int y,
                             GtkSelectionData *sel, guint info, guint time, Doc *d) {
    (void)x; (void)y; (void)info; (void)d;
    gchar **uris = gtk_selection_data_get_uris(sel);
    if (!uris) return;
    for (int i = 0; uris[i]; i++) {
        GFile *f = g_file_new_for_uri(uris[i]);
        open_file(f, 0, 0, FALSE);
        g_object_unref(f);
    }
    g_strfreev(uris);
    gtk_drag_finish(ctx, TRUE, FALSE, time);
    g_signal_stop_emission_by_name(w, "drag-data-received");
}

static void on_tab_close(GtkButton *b, Doc *d) {
    (void)b;
    doc_close(d, TRUE);
}

static gboolean on_tab_press(GtkWidget *w, GdkEventButton *ev, Doc *d) {
    (void)w;
    if (ev->type == GDK_BUTTON_PRESS && ev->button == 2) {
        doc_close(d, TRUE);
        return TRUE;
    }
    return FALSE;
}

static void nb_tabs_update(void) {
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(g_nb),
        gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb)) > 1);
}

static Doc *doc_new(void) {
    Doc *d = g_new0(Doc, 1);
    d->undo = g_ptr_array_new_with_free_func(step_free);
    d->redo = g_ptr_array_new_with_free_func(step_free);
    d->gutter_w = -1;
    d->stags = g_ptr_array_new();
    d->st = g_array_new(FALSE, TRUE, sizeof(guint64));
    d->hl_from = G_MAXINT;
    d->hl_min = -1;
    d->vheads = g_array_new(FALSE, FALSE, sizeof(VHead));
    d->manon = g_ptr_array_new();
    d->mhrs = g_ptr_array_new();

    d->buf = gtk_text_buffer_new(NULL);
    d->t_line = gtk_text_buffer_create_tag(d->buf, "line", NULL);
    {
        GdkRGBA c = { CHG_R, CHG_G, CHG_B, 0.22 };
        d->t_chg = gtk_text_buffer_create_tag(d->buf, "changed",
            "paragraph-background-rgba", &c, NULL);
        d->t_mark = gtk_text_buffer_create_tag(d->buf, "changed-mark", NULL);
    }
    d->t_search = gtk_text_buffer_create_tag(d->buf, "search", NULL);
    GdkRGBA hl = { 1.0, 0.75, 0.0, 0.45 };
    g_object_set(d->t_search, "background-rgba", &hl, NULL);
    g_signal_connect(d->buf, "insert-text", G_CALLBACK(on_insert_text), d);
    g_signal_connect(d->buf, "delete-range", G_CALLBACK(on_delete_range), d);
    g_signal_connect(d->buf, "insert-text", G_CALLBACK(hl_on_insert), d);
    g_signal_connect(d->buf, "delete-range", G_CALLBACK(hl_on_delete), d);
    g_signal_connect(d->buf, "begin-user-action", G_CALLBACK(on_begin_ua), d);
    g_signal_connect(d->buf, "end-user-action", G_CALLBACK(on_end_ua), d);
    g_signal_connect(d->buf, "modified-changed", G_CALLBACK(on_modified_changed), d);
    g_signal_connect_after(d->buf, "changed", G_CALLBACK(on_changed), d);
    g_signal_connect_after(d->buf, "mark-set", G_CALLBACK(on_mark_set), d);

    d->view = gtk_text_view_new_with_buffer(d->buf);
    g_object_unref(d->buf);
    gtk_style_context_add_class(gtk_widget_get_style_context(d->view), "cocon-code");
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(d->view), s_wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(d->view), 4);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(d->view), 4);
    g_signal_connect(d->view, "style-updated", G_CALLBACK(on_style_updated), d);
    g_signal_connect_after(d->view, "draw", G_CALLBACK(on_view_draw), d);
    g_signal_connect(d->view, "key-press-event", G_CALLBACK(on_view_key), d);
    g_signal_connect_after(d->view, "toggle-overwrite", G_CALLBACK(on_toggle_overwrite), d);
    g_signal_connect(d->view, "populate-popup", G_CALLBACK(on_populate_popup), d);
    g_signal_connect(d->view, "drag-data-received", G_CALLBACK(on_drag_received), d);
    /* uri targets first, or a file manager's text/plain wins */
    GtkTargetList *old = gtk_drag_dest_get_target_list(d->view);
    GtkTargetList *tl = gtk_target_list_new(NULL, 0);
    gtk_target_list_add_uri_targets(tl, 0);
    if (old) {
        int n;
        GtkTargetEntry *te = gtk_target_table_new_from_list(old, &n);
        gtk_target_list_add_table(tl, te, n);
        gtk_target_table_free(te, n);
    }
    gtk_drag_dest_set_target_list(d->view, tl);
    gtk_target_list_unref(tl);

    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(sw), d->view);
    d->stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(d->stack), sw, "source");
    d->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_pack2(GTK_PANED(d->paned), d->stack, TRUE, FALSE);
    d->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_end(GTK_BOX(d->page), d->paned, TRUE, TRUE, 0);
    g_object_set_data(G_OBJECT(d->page), "doc", d);

    /* tab label: name + close button, middle click closes */
    GtkWidget *ev = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(ev), FALSE);
    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    d->label = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(hb), d->label, TRUE, TRUE, 0);
    GtkWidget *x = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(x), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(x, FALSE);
    gtk_widget_set_tooltip_text(x, _("Close"));
    g_signal_connect(x, "clicked", G_CALLBACK(on_tab_close), d);
    gtk_box_pack_start(GTK_BOX(hb), x, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(ev), hb);
    g_signal_connect(ev, "button-press-event", G_CALLBACK(on_tab_press), d);
    gtk_widget_show_all(ev);

    d->untitled = untitled_next();
    doc_set_file(d, NULL);
    gtk_widget_show_all(d->page);
    int n = gtk_notebook_get_current_page(GTK_NOTEBOOK(g_nb));
    n = gtk_notebook_insert_page(GTK_NOTEBOOK(g_nb), d->page, ev, n + 1);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(g_nb), d->page, TRUE);
    gtk_container_child_set(GTK_CONTAINER(g_nb), d->page, "tab-expand", FALSE, NULL);
    nb_tabs_update();
    gtk_notebook_set_current_page(GTK_NOTEBOOK(g_nb), n);
    current_line_update(d);
    return d;
}

/* ---------- font ---------- */

/* Theme accent as "#rrggbb": Adwaita names it theme_selected_bg_color,
 * the SliTaz themes selected_bg_color (same orange in light and dark).
 * An unknown @name would void the whole CSS rule, so look it up here. */
static gchar *theme_accent(void) {
    GtkStyleContext *sc = gtk_style_context_new();
    gtk_style_context_set_screen(sc, gdk_screen_get_default());
    GdkRGBA c;
    if (!gtk_style_context_lookup_color(sc, "theme_selected_bg_color", &c) &&
        !gtk_style_context_lookup_color(sc, "selected_bg_color", &c))
        gdk_rgba_parse(&c, "#fcaf3e");
    g_object_unref(sc);
    return g_strdup_printf("#%02x%02x%02x", (int)(c.red * 255),
                           (int)(c.green * 255), (int)(c.blue * 255));
}

static void font_apply(void) {
    gchar *acc = theme_accent();
    PangoFontDescription *fd = pango_font_description_from_string(s_font);
    const char *fam = pango_font_description_get_family(fd);
    int size = pango_font_description_get_size(fd) / PANGO_SCALE;
    gboolean px = pango_font_description_get_size_is_absolute(fd);
    gchar *css = g_strdup_printf(
        "#cocon-edit textview.cocon-code { font-family: \"%s\"; font-size: %d%s; }\n"
        /* a compact status bar: flat buttons as tall as the labels */
        "#cocon-edit #statusbar button { padding: 3px 6px; min-height: 0; border-width: 0; }\n"
        /* Copy over a code block: accent outline, not mistaken for code */
        "#cocon-edit textview.cocon-md button.cocon-copy { padding: 0 8px; min-height: 0;"
        " font-size: smaller; color: %s; background: none;"
        " border: 1px solid alpha(%s, 0.55); border-radius: 4px; }\n"
        "#cocon-edit textview.cocon-md button.cocon-copy:hover {"
        " background: alpha(%s, 0.15); }\n",
        fam ? fam : "Monospace", size > 0 ? size : 10, px ? "px" : "pt",
        acc, acc, acc);
    g_free(acc);
    gtk_css_provider_load_from_data(g_font_css, css, -1, NULL);
    g_free(css);
    pango_font_description_free(fd);
}

/* ---------- actions ---------- */

static void a_new(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = doc_new();
    gtk_widget_grab_focus(d->view);
    title_update();
    status_update();
}

static void a_open(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = cur();
    GtkWidget *dl = gtk_file_chooser_dialog_new(_("Open"), GTK_WINDOW(g_win),
        GTK_FILE_CHOOSER_ACTION_OPEN, _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_Open"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dl), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dl), GTK_RESPONSE_ACCEPT);
    if (d && d->file) {
        GFile *par = g_file_get_parent(d->file);
        if (par) {
            gtk_file_chooser_set_current_folder_file(GTK_FILE_CHOOSER(dl), par, NULL);
            g_object_unref(par);
        }
    }
    GSList *files = NULL;
    if (gtk_dialog_run(GTK_DIALOG(dl)) == GTK_RESPONSE_ACCEPT)
        files = gtk_file_chooser_get_files(GTK_FILE_CHOOSER(dl));
    gtk_widget_destroy(dl);
    for (GSList *l = files; l; l = l->next)
        open_file(l->data, 0, 0, FALSE);
    g_slist_free_full(files, g_object_unref);
}

static void a_open_recent(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)u;
    GFile *f = g_file_new_for_path(g_variant_get_string(p, NULL));
    open_file(f, 0, 0, FALSE);
    g_object_unref(f);
}

static void a_save(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = cur();
    if (d) doc_save(d, FALSE);
}

static void a_save_as(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = cur();
    if (d) doc_save(d, TRUE);
}

static void a_close(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = cur();
    if (d) doc_close(d, TRUE);
}

static void a_root(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = cur();
    if (d && d->file) on_info_response(NULL, 1, d);
}

static void a_undo(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    undo_redo(cur(), FALSE);
}

static void a_redo(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    undo_redo(cur(), TRUE);
}

static void a_find(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    find_show(FALSE);
}

static void a_replace(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    find_show(TRUE);
}

static void a_find_next(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    if (!*gtk_entry_get_text(GTK_ENTRY(f_entry))) { find_show(FALSE); return; }
    find_go(1, -1);
}

static void a_find_prev(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    if (!*gtk_entry_get_text(GTK_ENTRY(f_entry))) { find_show(FALSE); return; }
    find_go(-1, -1);
}

static void a_comment(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = cur();
    if (d) comment_toggle(d);
}

static void a_syntax(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)u;
    Doc *d = cur();
    if (d) doc_set_syntax(d, syn_find(g_variant_get_string(p, NULL)));
}

/* The status bar and the Syntax menu follow the current doc */
static void tools_menu_fill(void);

static void syntax_state_sync(void) {
    Doc *d = cur();
    if (!d || !g_st_syn) return;
    tools_menu_fill();
    GAction *a = g_action_map_lookup_action(G_ACTION_MAP(g_win), "syntax");
    g_simple_action_set_state(G_SIMPLE_ACTION(a),
        g_variant_new_string(d->syn ? d->syn->name : ""));
    gtk_button_set_label(GTK_BUTTON(g_st_syn), d->syn ? d->syn->name : _("Plain Text"));
}

/* Syntax picker: a popover of fixed height, a filter entry on top of a
 * scrolled list (nano brings some 40 syntaxes) */
static GtkWidget *g_syn_pop, *g_syn_list, *g_syn_filter;

static void on_syn_row(GtkListBox *lb, GtkListBoxRow *row, gpointer u) {
    (void)lb; (void)u;
    const char *n = g_object_get_data(G_OBJECT(row), "syn");
    g_action_group_activate_action(G_ACTION_GROUP(g_win), "syntax", g_variant_new_string(n));
    gtk_popover_popdown(GTK_POPOVER(g_syn_pop));
    Doc *d = cur();
    if (d) gtk_widget_grab_focus(d->view);
}

static gboolean syn_filter(GtkListBoxRow *row, gpointer u) {
    (void)u;
    const char *f = gtk_entry_get_text(GTK_ENTRY(g_syn_filter));
    if (!*f) return TRUE;
    const char *n = g_object_get_data(G_OBJECT(row), "syn");
    if (!*n) n = _("Plain Text");
    gchar *a = g_utf8_casefold(n, -1), *b = g_utf8_casefold(f, -1);
    gboolean ok = strstr(a, b) != NULL;
    g_free(a);
    g_free(b);
    return ok;
}

static void on_syn_filter(GtkSearchEntry *e, gpointer u) {
    (void)e; (void)u;
    gtk_list_box_invalidate_filter(GTK_LIST_BOX(g_syn_list));
}

/* Enter in the filter picks the first row left */
static void on_syn_filter_activate(GtkEntry *e, gpointer u) {
    (void)e; (void)u;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(g_syn_list));
    for (GList *l = rows; l; l = l->next)
        if (gtk_widget_get_child_visible(l->data)) {
            on_syn_row(NULL, l->data, NULL);
            break;
        }
    g_list_free(rows);
}

/* Once the list has its size: select the current syntax, scroll to it */
static gboolean syn_pop_scroll(gpointer u) {
    (void)u;
    Doc *d = cur();
    const char *curn = d && d->syn ? d->syn->name : "";
    GList *rows = gtk_container_get_children(GTK_CONTAINER(g_syn_list));
    for (GList *l = rows; l; l = l->next)
        if (!strcmp(g_object_get_data(G_OBJECT(l->data), "syn"), curn)) {
            gtk_list_box_select_row(GTK_LIST_BOX(g_syn_list), l->data);
            GtkAllocation a;
            gtk_widget_get_allocation(l->data, &a);
            GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
                GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(g_syn_list, GTK_TYPE_SCROLLED_WINDOW)));
            gtk_adjustment_set_value(adj, a.y - (gtk_adjustment_get_page_size(adj) - a.height) / 2);
            break;
        }
    g_list_free(rows);
    return G_SOURCE_REMOVE;
}

/* On open: empty filter, focus in it, the current syntax in view */
static void on_syn_pop_show(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    gtk_entry_set_text(GTK_ENTRY(g_syn_filter), "");
    gtk_widget_grab_focus(g_syn_filter);
    g_idle_add_full(G_PRIORITY_LOW, syn_pop_scroll, NULL, NULL);
}

static GtkWidget *syntax_picker(GtkWidget *button) {
    g_syn_pop = gtk_popover_new(button);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(box), 6);
    g_syn_filter = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_syn_filter), _("Filter"));
    g_signal_connect(g_syn_filter, "search-changed", G_CALLBACK(on_syn_filter), NULL);
    g_signal_connect(g_syn_filter, "activate", G_CALLBACK(on_syn_filter_activate), NULL);
    gtk_box_pack_start(GTK_BOX(box), g_syn_filter, FALSE, FALSE, 0);

    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_widget_set_size_request(sw, 200, 300);
    g_syn_list = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(g_syn_list), TRUE);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(g_syn_list), syn_filter, NULL, NULL);
    g_signal_connect(g_syn_list, "row-activated", G_CALLBACK(on_syn_row), NULL);

    GPtrArray *names = g_ptr_array_new();
    g_ptr_array_add(names, "");
    for (guint i = 0; i < g_syntaxes->len; i++)
        g_ptr_array_add(names, ((Syntax *)g_ptr_array_index(g_syntaxes, i))->name);
    g_ptr_array_sort(names, cmp_str);
    for (guint i = 0; i < names->len; i++) {
        const char *n = g_ptr_array_index(names, i);
        GtkWidget *l = gtk_label_new(*n ? n : _("Plain Text"));
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_widget_set_margin_start(l, 8);
        gtk_widget_set_margin_end(l, 8);
        gtk_widget_set_margin_top(l, 3);
        gtk_widget_set_margin_bottom(l, 3);
        GtkWidget *row = gtk_list_box_row_new();
        gtk_container_add(GTK_CONTAINER(row), l);
        g_object_set_data(G_OBJECT(row), "syn", (gpointer)n);  /* names live as long as the app */
        gtk_container_add(GTK_CONTAINER(g_syn_list), row);
    }
    g_ptr_array_free(names, TRUE);
    gtk_container_add(GTK_CONTAINER(sw), g_syn_list);
    gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(g_syn_pop), box);
    gtk_widget_show_all(box);
    g_signal_connect(g_syn_pop, "show", G_CALLBACK(on_syn_pop_show), NULL);
    return g_syn_pop;
}

static GtkWidget *g_viewbtn;

/* The header button: View on a Markdown source, Edit on its view */
static void view_button_sync(void) {
    Doc *d = cur();
    if (!g_viewbtn) return;
    gtk_widget_set_visible(g_viewbtn, d && is_md(d));
    if (d) gtk_button_set_label(GTK_BUTTON(g_viewbtn), d->viewing ? _("_Edit") : _("_View"));
}

static void a_view(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *d = cur();
    if (d) md_show(d, !d->viewing);
}

static void a_outline(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)p; (void)u;
    s_outline = !s_outline;
    g_simple_action_set_state(a, g_variant_new_boolean(s_outline));
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb));
    for (int i = 0; i < n; i++)
        md_ui_update(doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), i)));
    conf_save();
}

static void a_goto(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    Doc *gd = cur();
    if (gd && gd->viewing) md_show(gd, FALSE);
    gtk_entry_set_text(GTK_ENTRY(g_goto_entry), "");
    gtk_popover_popup(GTK_POPOVER(g_goto_pop));
    gtk_widget_grab_focus(g_goto_entry);
}

static void views_apply(void) {
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb));
    for (int i = 0; i < n; i++) {
        Doc *d = doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), i));
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(d->view), s_wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
        tabs_update(d);
        gutter_update(d);
        gtk_widget_queue_draw(d->view);
    }
    status_update();
    conf_save();
}

static void a_toggle(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)p;
    gboolean *opt = u;
    *opt = !*opt;
    g_simple_action_set_state(a, g_variant_new_boolean(*opt));
    views_apply();
}

static void a_tab_width(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)u;
    s_tabw = CLAMP(atoi(g_variant_get_string(p, NULL)), 1, 16);
    g_simple_action_set_state(a, p);
    views_apply();
}

/* ---------- last session ---------- */

/* [session] files=path:line:col;... current=N, written on quit */
static void session_save(void) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, g_conf, G_KEY_FILE_KEEP_COMMENTS, NULL);
    GPtrArray *v = g_ptr_array_new_with_free_func(g_free);
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb)), current = 0;
    for (int i = 0; i < n; i++) {
        Doc *d = doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), i));
        gchar *path = d->file ? g_file_get_path(d->file) : NULL;
        if (!path) continue;
        if (g_str_has_prefix(path, HELPDIR "/")) {     /* F1 opens it */
            g_free(path);
            continue;
        }
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_mark(d->buf, &it, gtk_text_buffer_get_insert(d->buf));
        if (d == cur()) current = v->len;
        g_ptr_array_add(v, g_strdup_printf("%s:%d:%d", path,
            gtk_text_iter_get_line(&it) + 1, gtk_text_iter_get_line_offset(&it) + 1));
        g_free(path);
    }
    g_key_file_set_string_list(kf, "session", "files", (const gchar * const *)v->pdata, v->len);
    g_key_file_set_integer(kf, "session", "current", current);
    g_key_file_save_to_file(kf, g_conf, NULL);
    g_ptr_array_free(v, TRUE);
    g_key_file_free(kf);
}

static int session_restore(void) {
    GKeyFile *kf = g_key_file_new();
    int opened = 0;
    if (g_key_file_load_from_file(kf, g_conf, G_KEY_FILE_NONE, NULL)) {
        gchar **v = g_key_file_get_string_list(kf, "session", "files", NULL, NULL);
        int current = g_key_file_get_integer(kf, "session", "current", NULL);
        Doc *show = NULL;
        for (int i = 0; v && v[i]; i++) {
            int line = 0, col = 0;
            char *c = strrchr(v[i], ':');
            if (c) { col = atoi(c + 1); *c = 0; c = strrchr(v[i], ':'); }
            if (c) { line = atoi(c + 1); *c = 0; }
            if (!g_file_test(v[i], G_FILE_TEST_IS_REGULAR)) continue;
            GFile *f = g_file_new_for_path(v[i]);
            open_file(f, line, col, FALSE);
            g_object_unref(f);
            if (i == current) show = cur();
            opened++;
        }
        if (show) doc_show(show);
        g_strfreev(v);
    }
    g_key_file_free(kf);
    return opened;
}

/* ---------- preferences ---------- */

static void action_state(const char *name, GVariant *v) {
    GAction *a = g_action_map_lookup_action(G_ACTION_MAP(g_win), name);
    if (a) g_simple_action_set_state(G_SIMPLE_ACTION(a), v);
    else g_variant_unref(g_variant_ref_sink(v));
}

static void on_pref_check(GtkToggleButton *b, gboolean *opt) {
    *opt = gtk_toggle_button_get_active(b);
    action_state("wrap", g_variant_new_boolean(s_wrap));
    action_state("line-numbers", g_variant_new_boolean(s_lnum));
    action_state("spaces", g_variant_new_boolean(s_spaces));
    action_state("outline", g_variant_new_boolean(s_outline));
    if (opt == &s_outline) {
        int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb));
        for (int i = 0; i < n; i++)
            md_ui_update(doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), i)));
    }
    views_apply();
}

static void on_pref_tabw(GtkSpinButton *sb, gpointer u) {
    (void)u;
    s_tabw = gtk_spin_button_get_value_as_int(sb);
    gchar t[8];
    g_snprintf(t, sizeof t, "%d", s_tabw);
    action_state("tab-width", g_variant_new_string(t));
    views_apply();
}

static void on_pref_font(GtkFontButton *fb, gpointer u) {
    (void)u;
    gchar *f = gtk_font_chooser_get_font(GTK_FONT_CHOOSER(fb));
    if (!f) return;
    g_free(s_font);
    s_font = f;
    font_apply();
    conf_save();
}

static void a_prefs(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    GtkWidget *dl = gtk_dialog_new_with_buttons(_("Preferences"), GTK_WINDOW(g_win),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT | GTK_DIALOG_USE_HEADER_BAR,
        NULL, NULL);
    gtk_window_set_default_size(GTK_WINDOW(dl), 440, -1);
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 10);
    gtk_grid_set_column_spacing(GTK_GRID(g), 24);
    gtk_container_set_border_width(GTK_CONTAINER(g), 24);
    int row = 0;

    GtkWidget *l = gtk_label_new_with_mnemonic(_("_Font"));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    GtkWidget *fb = gtk_font_button_new_with_font(s_font);
    gtk_widget_set_hexpand(fb, TRUE);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), fb);
    g_signal_connect(fb, "font-set", G_CALLBACK(on_pref_font), NULL);
    gtk_grid_attach(GTK_GRID(g), l, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(g), fb, 1, row++, 1, 1);

    l = gtk_label_new_with_mnemonic(_("_Tab width"));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    GtkWidget *sp = gtk_spin_button_new_with_range(1, 16, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), s_tabw);
    gtk_widget_set_halign(sp, GTK_ALIGN_START);
    gtk_label_set_mnemonic_widget(GTK_LABEL(l), sp);
    g_signal_connect(sp, "value-changed", G_CALLBACK(on_pref_tabw), NULL);
    gtk_grid_attach(GTK_GRID(g), l, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(g), sp, 1, row++, 1, 1);

    /* Three groups (editing, Markdown, session), a gap before each */
    static const struct { const char *label; gboolean *opt; int gap; } checks[] = {
        { N_("Insert _spaces for Tab"), &s_spaces, 1 },
        { N_("_Wrap lines"), &s_wrap, 0 },
        { N_("Line _numbers"), &s_lnum, 0 },
        { N_("Open Markdown files in the _view"), &s_mdview, 1 },
        { N_("Markdown _outline"), &s_outline, 0 },
        { N_("_Reopen the last files when started without any"), &s_session, 1 },
    };
    for (guint i = 0; i < G_N_ELEMENTS(checks); i++) {
        GtkWidget *c = gtk_check_button_new_with_mnemonic(_(checks[i].label));
        if (checks[i].gap) gtk_widget_set_margin_top(c, 10);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c), *checks[i].opt);
        g_signal_connect(c, "toggled", G_CALLBACK(on_pref_check), checks[i].opt);
        gtk_grid_attach(GTK_GRID(g), c, 0, row++, 2, 1);
    }
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dl))), g);
    gtk_widget_show_all(dl);
    gtk_dialog_run(GTK_DIALOG(dl));
    gtk_widget_destroy(dl);
}

/* Help: a Markdown page, help.<lang>.md for the first of the user's
 * languages that has one (fr_FR, then fr), else help.md in English.
 * A translator adds a file, no code. Installed in HELPDIR, else taken
 * from data/help when run from the repo. */
static gchar *help_file(void) {
    gchar *dir = g_file_test(HELPDIR, G_FILE_TEST_IS_DIR) ? g_strdup(HELPDIR)
                                                           : data_dir("help");
    const gchar * const *lang = g_get_language_names();
    gchar *path = NULL;
    for (int i = 0; lang[i] && !path; i++) {
        if (!strcmp(lang[i], "C") || strchr(lang[i], '.') || strchr(lang[i], '@'))
            continue;
        gchar *n = g_strdup_printf("help.%s.md", lang[i]);
        path = g_build_filename(dir, n, NULL);
        g_free(n);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            g_free(path);
            path = NULL;
        }
    }
    if (!path) path = g_build_filename(dir, "help.md", NULL);
    g_free(dir);
    return path;
}

/* F1: the help in a read-only tab, in the view; again: back to it */
static void a_help(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    gchar *path = help_file();
    if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        GFile *f = g_file_new_for_path(path);
        g_help = TRUE;
        open_file(f, 0, 0, TRUE);
        g_help = FALSE;
        g_object_unref(f);
    } else
        error_dialog(_("The help is not installed"), path);
    g_free(path);
}

static void a_about(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    const char *authors[] = { "Christophe Lincoln <pankso@slitaz.org>", NULL };
    gtk_show_about_dialog(GTK_WINDOW(g_win),
        "program-name", "Cocon Edit", "version", VERSION,
        "logo-icon-name", "cocon-edit",
        "comments", _("Light text and code editor with a Markdown viewer"),
        "website", "https://slitaz.org", "license-type", GTK_LICENSE_BSD,
        "authors", authors, "translator-credits", _("translator-credits"),
        NULL);
}

static gboolean close_all(void) {
    while (gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb)) > 0) {
        Doc *d = doc_of(gtk_notebook_get_nth_page(GTK_NOTEBOOK(g_nb), 0));
        if (!doc_can_close(d)) return FALSE;
        gtk_notebook_remove_page(GTK_NOTEBOOK(g_nb), 0);
        doc_free(d);
    }
    return TRUE;
}

static void win_size_save(void) {
    if (!gtk_window_is_maximized(GTK_WINDOW(g_win)))
        gtk_window_get_size(GTK_WINDOW(g_win), &s_width, &s_height);
    conf_save();
}

static void a_quit(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    win_size_save();
    session_save();
    if (close_all()) gtk_widget_destroy(g_win);
    else if (!gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb))) doc_new();
}

/* ---------- actions: tools, check, format ---------- */

/* An action is an executable with a comment header (see README):
 *   # Name: Trim trailing spaces
 *   # Input: selection | document | none
 *   # Output: replace | insert | panel | message | none
 *   # Key: <Ctrl><Alt>t
 *   # Syntax: sh c
 * Input on stdin, output by its kind. One runs at a time, async, with
 * a timeout and a Stop button. The syntax `linter` and `formatter` run
 * as Check (F7) and Format on a copy of the buffer. */

typedef struct {
    gchar *id, *name, *path, *input, *output;
    gchar **syntaxes;   /* NULL: every syntax */
} Tool;

static GPtrArray *g_tools;
static GMenu *g_tools_menu;
static void act_enable(const char *name, gboolean on);

static void tool_free(gpointer p) {
    Tool *t = p;
    g_free(t->id); g_free(t->name); g_free(t->path); g_free(t->input); g_free(t->output);
    g_strfreev(t->syntaxes);
    g_free(t);
}

static gchar *user_tools_dir(void) {
    return g_build_filename(g_get_user_config_dir(), "cocon", "edit", "tools", NULL);
}

static void tools_scan_dir(const char *dir) {
    GDir *dh = g_dir_open(dir, 0, NULL);
    if (!dh) return;
    const char *n;
    while ((n = g_dir_read_name(dh))) {
        if (*n == '.' || g_str_has_suffix(n, "~")) continue;
        gboolean have = FALSE;          /* the user's copy hides ours */
        for (guint i = 0; i < g_tools->len && !have; i++)
            have = !strcmp(((Tool *)g_ptr_array_index(g_tools, i))->id, n);
        gchar *path = g_build_filename(dir, n, NULL);
        gchar *data = NULL;
        if (have || !g_file_test(path, G_FILE_TEST_IS_REGULAR) || access(path, X_OK)
            || !g_file_get_contents(path, &data, NULL, NULL)) {
            g_free(path);
            g_free(data);
            continue;
        }
        Tool *t = g_new0(Tool, 1);
        t->id = g_strdup(n);
        t->path = path;
        gchar *key = NULL;
        char **lines = g_strsplit(data, "\n", 40);
        for (int i = 0; lines[i] && i < 40; i++) {
            char *l = lines[i];
            if (*l != '#') continue;
            l++;
            while (*l == ' ' || *l == '\t') l++;
            char *c = strchr(l, ':');
            if (!c) continue;
            gchar *k = g_ascii_strdown(l, c - l), *v = g_strstrip(g_strdup(c + 1));
            /* the value stops at two spaces: room for a comment */
            char *cut = strstr(v, "  ");
            if (cut) *cut = 0;
            gchar **dst = !strcmp(k, "name") ? &t->name : !strcmp(k, "input") ? &t->input
                : !strcmp(k, "output") ? &t->output : !strcmp(k, "key") ? &key : NULL;
            if (dst && !*dst) *dst = g_strdup(v);
            else if (!strcmp(k, "syntax") && !t->syntaxes && *v)
                t->syntaxes = g_regex_split_simple("[\\s,]+", v, 0, 0);
            g_free(k);
            g_free(v);
        }
        g_strfreev(lines);
        g_free(data);
        if (!t->name) t->name = g_strdup(n);
        if (!t->input) t->input = g_strdup("selection");
        if (!t->output) t->output = g_strdup("panel");
        g_ptr_array_add(g_tools, t);
        if (key && *key) {
            gchar *an = g_action_print_detailed_name("win.tool", g_variant_new_string(t->id));
            const char *ks[] = { key, NULL };
            gtk_application_set_accels_for_action(g_app, an, ks);
            g_free(an);
        }
        g_free(key);
    }
    g_dir_close(dh);
}

static void tools_scan(void) {
    if (g_tools) g_ptr_array_free(g_tools, TRUE);
    g_tools = g_ptr_array_new_with_free_func(tool_free);
    gchar *user = user_tools_dir(), *ours = data_dir("tools");
    tools_scan_dir(user);
    tools_scan_dir(ours);
    if (dbg()) g_printerr("cocon-edit: %u tools (%s, %s)\n", g_tools->len, user, ours);
    g_free(user);
    g_free(ours);
}

static gboolean tool_fits(Tool *t, Doc *d) {
    if (!t->syntaxes) return TRUE;
    for (int i = 0; t->syntaxes[i]; i++)
        if (d && d->syn && !g_ascii_strcasecmp(t->syntaxes[i], d->syn->name)) return TRUE;
    return FALSE;
}

static int tool_cmp(gconstpointer a, gconstpointer b) {
    return g_utf8_collate((*(Tool **)a)->name, (*(Tool **)b)->name);
}

/* The Tools submenu for the current tab: check, format, then the
 * actions of its syntax, then the folder to add one. */
static void tools_menu_fill(void) {
    if (!g_tools_menu || !g_tools) return;
    Doc *d = cur();
    g_menu_remove_all(g_tools_menu);
    GMenu *s = g_menu_new();
    if (d && d->syn && d->syn->linter) g_menu_append(s, _("_Check"), "win.check");
    if (d && d->syn && d->syn->formatter) g_menu_append(s, _("_Format"), "win.format");
    if (g_menu_model_get_n_items(G_MENU_MODEL(s)))
        g_menu_append_section(g_tools_menu, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_ptr_array_sort(g_tools, tool_cmp);
    for (guint i = 0; i < g_tools->len; i++) {
        Tool *t = g_ptr_array_index(g_tools, i);
        if (!tool_fits(t, d)) continue;
        GMenuItem *mi = g_menu_item_new(t->name, NULL);
        g_menu_item_set_action_and_target_value(mi, "win.tool", g_variant_new_string(t->id));
        g_menu_append_item(s, mi);
        g_object_unref(mi);
    }
    g_menu_append_section(g_tools_menu, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_menu_append(s, _("Output _Panel"), "win.panel");
    g_menu_append(s, _("Open the Tools _Folder"), "win.tools-folder");
    g_menu_append(s, _("_Reload the Tools"), "win.tools-reload");
    g_menu_append_section(g_tools_menu, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
}

/* ---- the output panel: text, links to file:line, a Stop button ---- */

typedef struct { int s, e; gchar *path; int line, col; } PLink;  /* path NULL: the run's doc */

static GtkWidget *g_panel, *g_panel_title, *g_panel_stop, *g_panel_view;
static GArray *g_plinks;
static Doc *g_panel_doc;    /* the doc the panel output is about */
static gchar *g_panel_cwd;

static void panel_show(gboolean on) {
    gtk_widget_set_visible(g_panel, on);
    GAction *a = g_action_map_lookup_action(G_ACTION_MAP(g_win), "panel");
    if (a) g_simple_action_set_state(G_SIMPLE_ACTION(a), g_variant_new_boolean(on));
}

static void plinks_clear(void) {
    for (guint i = 0; i < g_plinks->len; i++) g_free(g_array_index(g_plinks, PLink, i).path);
    g_array_set_size(g_plinks, 0);
}

/* file:line[:col], line:col at a line start, "line N" anywhere */
static void panel_links(GtkTextBuffer *b, const char *text, const char *docpath) {
    static GRegex *r1, *r2, *r3;
    if (!r1) {
        r1 = g_regex_new("^(?:In )?([^\\s:'\"]+):(\\d+)(?::(\\d+))?", G_REGEX_MULTILINE, 0, NULL);
        r2 = g_regex_new("^(\\d+):(\\d+)", G_REGEX_MULTILINE, 0, NULL);
        r3 = g_regex_new("\\bline (\\d+)", 0, 0, NULL);
    }
    GRegex *rs[] = { r1, r2, r3 };
    GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(b), "link");
    for (int k = 0; k < 3; k++) {
        GMatchInfo *mi;
        g_regex_match(rs[k], text, 0, &mi);
        while (g_match_info_matches(mi)) {
            int s, e;
            g_match_info_fetch_pos(mi, 0, &s, &e);
            PLink l = { g_utf8_pointer_to_offset(text, text + s),
                        g_utf8_pointer_to_offset(text, text + e), NULL, 0, 0 };
            gboolean ok = TRUE;
            if (k == 0) {
                gchar *f = g_match_info_fetch(mi, 1), *ln = g_match_info_fetch(mi, 2),
                      *co = g_match_info_fetch(mi, 3);
                l.line = atoi(ln);
                l.col = co && *co ? atoi(co) : 0;
                gchar *bn = docpath ? g_path_get_basename(docpath) : NULL;
                if (!strcmp(f, "-") || !strcmp(f, "<stdin>") || (docpath && !strcmp(f, docpath))
                    || (bn && !strcmp(f, bn)))
                    l.path = NULL;
                else {
                    l.path = g_path_is_absolute(f) ? g_strdup(f)
                        : g_build_filename(g_panel_cwd ? g_panel_cwd : ".", f, NULL);
                    ok = g_file_test(l.path, G_FILE_TEST_IS_REGULAR);
                }
                g_free(bn);
                g_free(f); g_free(ln); g_free(co);
            } else {
                gchar *ln = g_match_info_fetch(mi, 1), *co = k == 1 ? g_match_info_fetch(mi, 2) : NULL;
                l.line = atoi(ln);
                l.col = co ? atoi(co) : 0;
                g_free(ln); g_free(co);
            }
            gboolean taken = FALSE;     /* r3 inside a r1 match: keep r1 */
            for (guint i = 0; ok && i < g_plinks->len; i++) {
                PLink *o = &g_array_index(g_plinks, PLink, i);
                taken |= l.s < o->e && o->s < l.e;
            }
            if (ok && !taken && l.line > 0) {
                GtkTextIter a, z;
                gtk_text_buffer_get_iter_at_offset(b, &a, l.s);
                gtk_text_buffer_get_iter_at_offset(b, &z, l.e);
                gtk_text_buffer_apply_tag(b, tag, &a, &z);
                g_array_append_val(g_plinks, l);
            } else
                g_free(l.path);
            g_match_info_next(mi, NULL);
        }
        g_match_info_free(mi);
    }
}

/* Fill the panel. docpath: how the output names the doc (a copy's path) */
static void panel_set(const char *title, const char *text, Doc *d, const char *docpath) {
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_panel_view));
    plinks_clear();
    gtk_label_set_text(GTK_LABEL(g_panel_title), title);
    gtk_text_buffer_set_text(b, text, -1);
    g_panel_doc = d;
    panel_links(b, text, docpath);
    panel_show(TRUE);
}

static void panel_open_link(PLink *l) {
    if (!l->path) {
        Doc *d = g_panel_doc;
        if (!d) return;
        if (d->viewing) md_show(d, FALSE);
        doc_show(d);
        goto_line(d, l->line, l->col);
        return;
    }
    GFile *f = g_file_new_for_path(l->path);
    open_file(f, l->line, l->col, FALSE);
    g_object_unref(f);
}

static gboolean on_panel_click(GtkWidget *w, GdkEventButton *ev, gpointer u) {
    (void)u;
    if (ev->button != 1 || ev->type != GDK_BUTTON_RELEASE) return FALSE;
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
    if (gtk_text_buffer_get_has_selection(b)) return FALSE;
    int bx, by;
    GtkTextIter it;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET,
        ev->x, ev->y, &bx, &by);
    gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(w), &it, bx, by);
    int off = gtk_text_iter_get_offset(&it);
    for (guint i = 0; i < g_plinks->len; i++) {
        PLink *l = &g_array_index(g_plinks, PLink, i);
        if (off >= l->s && off < l->e) { panel_open_link(l); return TRUE; }
    }
    return FALSE;
}

static gboolean on_panel_motion(GtkWidget *w, GdkEventMotion *ev, gpointer u) {
    (void)u;
    int bx, by;
    GtkTextIter it;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET,
        ev->x, ev->y, &bx, &by);
    gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(w), &it, bx, by);
    GtkTextTag *tag = gtk_text_tag_table_lookup(
        gtk_text_buffer_get_tag_table(gtk_text_view_get_buffer(GTK_TEXT_VIEW(w))), "link");
    static GdkCursor *hand;
    if (!hand) hand = gdk_cursor_new_from_name(gtk_widget_get_display(w), "pointer");
    gdk_window_set_cursor(gtk_text_view_get_window(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_TEXT),
        gtk_text_iter_has_tag(&it, tag) ? hand : NULL);
    return FALSE;
}

/* ---- running ---- */

enum { RUN_TOOL, RUN_CHECK, RUN_FORMAT };

typedef struct {
    int kind;
    gchar *name, *output;
    Doc *d;                 /* NULL once the tab is closed */
    GtkTextMark *ms, *me;   /* the input range (replace) */
    gboolean whole, nl;     /* input = whole doc; input ended with \n */
    gchar *tmpdir, *tmp;    /* check, format: the copy */
    GSubprocess *p;
    GCancellable *c;
    guint timeout;
    gboolean timed_out, stopped;
} Run;

static Run *g_run;
#define RUN_TIMEOUT 30

static void run_free(Run *r) {
    if (r->d && r->ms) gtk_text_buffer_delete_mark(r->d->buf, r->ms);
    if (r->d && r->me) gtk_text_buffer_delete_mark(r->d->buf, r->me);
    if (r->timeout) g_source_remove(r->timeout);
    if (r->tmp) g_unlink(r->tmp);
    if (r->tmpdir) g_rmdir(r->tmpdir);
    g_free(r->tmp); g_free(r->tmpdir);
    g_free(r->name); g_free(r->output);
    if (r->p) g_object_unref(r->p);
    if (r->c) g_object_unref(r->c);
    g_free(r);
}

static void run_forget(Doc *d) {
    if (g_panel_doc == d) g_panel_doc = NULL;
    if (g_run && g_run->d == d) {
        g_run->d = NULL;            /* the buffer and its marks go with the tab */
        g_run->ms = g_run->me = NULL;
    }
}

static void run_busy(gboolean on) {
    gtk_widget_set_visible(g_panel_stop, on);
    act_enable("check", !on);
    act_enable("format", !on);
    act_enable("tool", !on);
}

/* The action and what it started (a sleep keeps the pipes open): its
 * own process group, killed as a whole */
static void run_child_setup(gpointer u) {
    (void)u;
    setpgid(0, 0);
}

static void run_kill(Run *r) {
    const char *id = g_subprocess_get_identifier(r->p);
    if (id) kill(-atoi(id), SIGKILL);
    else g_subprocess_force_exit(r->p);
}

static gboolean run_timeout(gpointer u) {
    Run *r = u;
    r->timeout = 0;
    r->timed_out = TRUE;
    run_kill(r);
    return G_SOURCE_REMOVE;
}

static void on_panel_stop(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    if (!g_run) return;
    g_run->stopped = TRUE;
    run_kill(g_run);
}

static gchar *bytes_text(GBytes *b) {
    gsize n = 0;
    const gchar *s = b ? g_bytes_get_data(b, &n) : NULL;
    if (!s || !n) return g_strdup("");
    return g_utf8_make_valid(s, n);
}

static gchar *str_replace(const char *s, const char *from, const char *to) {
    if (!from || !*from) return g_strdup(s);
    char **v = g_strsplit(s, from, -1);
    gchar *o = g_strjoinv(to, v);
    g_strfreev(v);
    return o;
}

static void run_done(GObject *src, GAsyncResult *res, gpointer u) {
    Run *r = u;
    GBytes *bo = NULL, *be = NULL;
    GError *err = NULL;
    g_subprocess_communicate_finish(G_SUBPROCESS(src), res, &bo, &be, &err);
    g_run = NULL;
    run_busy(FALSE);
    gtk_label_set_text(GTK_LABEL(g_st_msg), "");    /* "Running…" */
    gchar *out = bytes_text(bo), *errs = bytes_text(be);
    if (bo) g_bytes_unref(bo);
    if (be) g_bytes_unref(be);
    gboolean ok = !err && g_subprocess_get_if_exited(r->p) && g_subprocess_get_exit_status(r->p) == 0;
    int status = g_subprocess_get_if_exited(r->p) ? g_subprocess_get_exit_status(r->p) : -1;
    Doc *d = r->d;
    gchar *disp = NULL;     /* the doc as the output should name it */
    if (r->tmp) {
        gchar *bn = d ? g_strdup(d->name) : g_path_get_basename(r->tmp);
        gchar *o2 = str_replace(out, r->tmp, bn), *e2 = str_replace(errs, r->tmp, bn);
        g_free(out); g_free(errs);
        out = o2; errs = e2;
        disp = bn;
    }
    gchar *both = g_strconcat(out, *out && *errs && out[strlen(out) - 1] != '\n' ? "\n" : "", errs, NULL);
    gchar *why = r->timed_out ? g_strdup_printf(_("%s: stopped after %d s"), r->name, RUN_TIMEOUT)
        : r->stopped ? g_strdup_printf(_("%s: stopped"), r->name)
        : err ? g_strdup_printf("%s: %s", r->name, err->message)
        : !ok ? g_strdup_printf(_("%s: exit status %d"), r->name, status) : NULL;

    if (r->kind == RUN_CHECK) {
        if (ok && !*g_strstrip(both)) {
            status_msg(_("Check: no problems found"));
            if (g_panel_doc == d || !g_panel_doc) panel_show(FALSE);
        } else {
            gchar *t = g_strdup_printf(_("Check: %s"), r->name);
            panel_set(t, *both ? both : why ? why : "", d, disp);
            g_free(t);
        }
    } else if (r->kind == RUN_FORMAT) {
        gchar *data = NULL;
        if (ok && d && g_file_get_contents(r->tmp, &data, NULL, NULL)) {
            gchar *u8 = g_utf8_make_valid(data, -1);
            GtkTextIter a, b;
            gtk_text_buffer_get_bounds(d->buf, &a, &b);
            gchar *old = gtk_text_buffer_get_slice(d->buf, &a, &b, TRUE);
            if (strcmp(old, u8)) {
                text_apply(d, u8, FALSE);
                status_msg(_("Formatted"));
            } else
                status_msg(_("Format: nothing to change"));
            g_free(old);
            g_free(u8);
            g_free(data);
            if (*g_strstrip(errs)) panel_set(r->name, errs, d, disp);
        } else {
            gchar *t = g_strdup_printf(_("Format: %s"), r->name);
            panel_set(t, *both ? both : why ? why : "", d, disp);
            g_free(t);
        }
    } else if (!ok && strcmp(r->output, "panel")) {
        if (*g_strstrip(both)) panel_set(r->name, both, d, NULL);
        status_msg(why);
    } else if (!strcmp(r->output, "replace") || !strcmp(r->output, "insert")) {
        gboolean rep = !strcmp(r->output, "replace");
        /* the input had no final newline: do not add one */
        if ((!rep || !r->nl) && g_str_has_suffix(out, "\n")) out[strlen(out) - 1] = 0;
        if (!d) ;
        else if (d->readonly) status_msg(_("Read only"));
        else if (rep && r->whole) {
            GtkTextIter a, b;
            gtk_text_buffer_get_bounds(d->buf, &a, &b);
            gchar *old = gtk_text_buffer_get_slice(d->buf, &a, &b, TRUE);
            if (strcmp(old, out)) text_apply(d, out, FALSE);
            else status_msg(_("Nothing to change"));
            g_free(old);
        } else {
            GtkTextIter a, b;
            if (rep) {
                gtk_text_buffer_get_iter_at_mark(d->buf, &a, r->ms);
                gtk_text_buffer_get_iter_at_mark(d->buf, &b, r->me);
            } else {
                gtk_text_buffer_get_selection_bounds(d->buf, &a, &b);
                b = a;
            }
            gchar *old = gtk_text_buffer_get_slice(d->buf, &a, &b, TRUE);
            if (!rep || strcmp(old, out)) {
                gtk_text_buffer_begin_user_action(d->buf);
                gtk_text_buffer_delete(d->buf, &a, &b);
                int off = gtk_text_iter_get_offset(&a);
                gtk_text_buffer_insert(d->buf, &a, out, -1);
                gtk_text_buffer_end_user_action(d->buf);
                if (rep) {      /* the new text stays selected */
                    gtk_text_buffer_get_iter_at_offset(d->buf, &b, off);
                    gtk_text_buffer_select_range(d->buf, &a, &b);
                }
            } else
                status_msg(_("Nothing to change"));
            g_free(old);
        }
        if (*g_strstrip(errs)) status_msg(errs);
    } else if (!strcmp(r->output, "panel")) {
        GString *g = g_string_new(both);
        if (why) {
            if (g->len && g->str[g->len - 1] != '\n') g_string_append_c(g, '\n');
            g_string_append_printf(g, "[%s]", why);
        }
        panel_set(r->name, g->str, d, NULL);
        g_string_free(g, TRUE);
    } else if (!strcmp(r->output, "message")) {
        char *nl = strchr(out, '\n');
        if (nl) *nl = 0;
        status_msg(*out ? out : *g_strstrip(errs) ? errs : r->name);
    }
    if (err) g_error_free(err);
    g_free(why);
    g_free(both);
    g_free(out);
    g_free(errs);
    g_free(disp);
    run_free(r);
}

/* Start argv in dir with input on stdin (NULL: none) */
static gboolean run_start(Run *r, char **argv, const char *dir, const char *input, Doc *d) {
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE
        | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    if (dir) g_subprocess_launcher_set_cwd(l, dir);
    g_subprocess_launcher_set_child_setup(l, run_child_setup, NULL, NULL);
    gchar *path = d && d->file ? g_file_get_path(d->file) : NULL;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(d->buf, &it, gtk_text_buffer_get_insert(d->buf));
    gchar *ln = g_strdup_printf("%d", gtk_text_iter_get_line(&it) + 1),
          *co = g_strdup_printf("%d", gtk_text_iter_get_line_offset(&it) + 1);
    g_subprocess_launcher_setenv(l, "COCON_EDIT_FILE", path ? path : "", TRUE);
    g_subprocess_launcher_setenv(l, "COCON_EDIT_LINE", ln, TRUE);
    g_subprocess_launcher_setenv(l, "COCON_EDIT_COLUMN", co, TRUE);
    g_subprocess_launcher_setenv(l, "COCON_EDIT_SYNTAX", d->syn ? d->syn->name : "", TRUE);
    g_free(path); g_free(ln); g_free(co);
    GError *e = NULL;
    if (dbg()) g_printerr("cocon-edit: run %s (cwd %s)\n", argv[0], dir ? dir : ".");
    r->p = g_subprocess_launcher_spawnv(l, (const char * const *)argv, &e);
    g_object_unref(l);
    if (!r->p) {
        gchar *m = g_strdup_printf("%s: %s", r->name, e->message);
        status_msg(m);
        g_free(m);
        g_error_free(e);
        run_free(r);
        return FALSE;
    }
    r->c = g_cancellable_new();
    GBytes *in = g_bytes_new(input ? input : "", input ? strlen(input) : 0);
    g_subprocess_communicate_async(r->p, in, r->c, run_done, r);
    g_bytes_unref(in);
    r->timeout = g_timeout_add_seconds(RUN_TIMEOUT, run_timeout, r);
    g_run = r;
    run_busy(TRUE);
    gchar *m = g_strdup_printf(_("Running %s…"), r->name);
    status_msg(m);
    g_free(m);
    return TRUE;
}

static gchar *doc_dir(Doc *d) {
    if (d->file) {
        GFile *p = g_file_get_parent(d->file);
        gchar *s = p ? g_file_get_path(p) : NULL;
        if (p) g_object_unref(p);
        if (s) return s;
    }
    return g_strdup(g_get_home_dir());
}

static gboolean run_idle_check(void) {
    if (!g_run) return TRUE;
    status_msg(_("An action is already running"));
    return FALSE;
}

static void a_tool(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)u;
    Doc *d = cur();
    if (!d || !run_idle_check()) return;
    const char *id = g_variant_get_string(p, NULL);
    Tool *t = NULL;
    for (guint i = 0; i < g_tools->len && !t; i++)
        if (!strcmp(((Tool *)g_ptr_array_index(g_tools, i))->id, id)) t = g_ptr_array_index(g_tools, i);
    if (!t) return;
    if (!tool_fits(t, d)) {
        gchar *m = g_strdup_printf(_("%s is not for this syntax"), t->name);
        status_msg(m);
        g_free(m);
        return;
    }
    gboolean edits = !strcmp(t->output, "replace") || !strcmp(t->output, "insert");
    if (edits && (d->readonly || d->viewing)) {
        status_msg(d->readonly ? _("Read only") : _("Switch to the source to edit (Ctrl+E)"));
        return;
    }
    Run *r = g_new0(Run, 1);
    r->kind = RUN_TOOL;
    r->name = g_strdup(t->name);
    r->output = g_strdup(t->output);
    r->d = d;
    gchar *input = NULL;
    if (strcmp(t->input, "none")) {
        GtkTextIter s, e;
        if (strcmp(t->input, "document") && !d->viewing
            && gtk_text_buffer_get_selection_bounds(d->buf, &s, &e))
            r->whole = FALSE;
        else {
            gtk_text_buffer_get_bounds(d->buf, &s, &e);
            r->whole = TRUE;
        }
        r->ms = gtk_text_buffer_create_mark(d->buf, NULL, &s, TRUE);
        r->me = gtk_text_buffer_create_mark(d->buf, NULL, &e, FALSE);
        input = gtk_text_buffer_get_slice(d->buf, &s, &e, TRUE);
        r->nl = g_str_has_suffix(input, "\n");
    }
    char *argv[] = { t->path, NULL };
    gchar *dir = doc_dir(d);
    g_free(g_panel_cwd);
    g_panel_cwd = g_strdup(dir);
    run_start(r, argv, dir, input, d);
    g_free(dir);
    g_free(input);
}

/* Check and Format: the syntax command + a copy of the buffer */
static void run_syntax_cmd(int kind) {
    Doc *d = cur();
    if (!d || !d->syn || !run_idle_check()) return;
    const char *cmd = kind == RUN_CHECK ? d->syn->linter : d->syn->formatter;
    if (!cmd) {
        status_msg(kind == RUN_CHECK ? _("No checker for this syntax") : _("No formatter for this syntax"));
        return;
    }
    if (kind == RUN_FORMAT && d->readonly) { status_msg(_("Read only")); return; }
    gchar **argv = NULL;
    if (!g_shell_parse_argv(cmd, NULL, &argv, NULL)) return;
    Run *r = g_new0(Run, 1);
    r->kind = kind;
    r->name = g_strdup(argv[0]);
    r->output = g_strdup("panel");
    r->d = d;
    r->tmpdir = g_dir_make_tmp("cocon-edit-XXXXXX", NULL);
    if (!r->tmpdir) { g_strfreev(argv); run_free(r); return; }
    r->tmp = g_build_filename(r->tmpdir, d->name, NULL);
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(d->buf, &s, &e);
    gchar *text = gtk_text_buffer_get_slice(d->buf, &s, &e, TRUE);
    gboolean ok = g_file_set_contents(r->tmp, text, -1, NULL);
    g_free(text);
    if (!ok) { g_strfreev(argv); run_free(r); return; }
    int n = g_strv_length(argv);
    argv = g_renew(gchar *, argv, n + 2);
    argv[n] = g_strdup(r->tmp);
    argv[n + 1] = NULL;
    gchar *dir = doc_dir(d);
    g_free(g_panel_cwd);
    g_panel_cwd = g_strdup(dir);
    run_start(r, argv, dir, NULL, d);
    g_free(dir);
    g_strfreev(argv);
}

static void a_check(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    run_syntax_cmd(RUN_CHECK);
}

static void a_format(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    run_syntax_cmd(RUN_FORMAT);
}

static void a_panel(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)p; (void)u;
    GVariant *st = g_action_get_state(G_ACTION(a));
    gboolean on = !g_variant_get_boolean(st);
    g_variant_unref(st);
    panel_show(on);
}

static void a_tools_folder(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    gchar *dir = user_tools_dir();
    g_mkdir_with_parents(dir, 0755);
    gchar *uri = g_filename_to_uri(dir, NULL, NULL);
    GError *e = NULL;
    if (uri && !gtk_show_uri_on_window(GTK_WINDOW(g_win), uri, GDK_CURRENT_TIME, &e)) {
        status_msg(e->message);
        g_error_free(e);
    }
    g_free(uri);
    g_free(dir);
}

static void a_tools_reload(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
    tools_scan();
    tools_menu_fill();
    gchar *m = g_strdup_printf(_("%u tools"), g_tools->len);
    status_msg(m);
    g_free(m);
}

static gboolean on_panel_key(GtkWidget *w, GdkEventKey *ev, gpointer u) {
    (void)w; (void)u;
    if (ev->keyval != GDK_KEY_Escape) return FALSE;
    panel_show(FALSE);
    Doc *d = cur();
    if (d) gtk_widget_grab_focus(d->viewing ? d->mview : d->view);
    return TRUE;
}

static void on_panel_close(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    panel_show(FALSE);
}

static GtkWidget *panel_build(void) {
    g_plinks = g_array_new(FALSE, FALSE, sizeof(PLink));
    g_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_name(g_panel, "panel");
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(h), 2);
    gtk_widget_set_margin_start(h, 6);
    g_panel_title = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_panel_title), 0);
    gtk_label_set_ellipsize(GTK_LABEL(g_panel_title), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_panel_title), "dim-label");
    gtk_box_pack_start(GTK_BOX(h), g_panel_title, TRUE, TRUE, 0);
    g_panel_stop = gtk_button_new_with_mnemonic(_("_Stop"));
    g_signal_connect(g_panel_stop, "clicked", G_CALLBACK(on_panel_stop), NULL);
    gtk_box_pack_start(GTK_BOX(h), g_panel_stop, FALSE, FALSE, 0);
    GtkWidget *x = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(x), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(x, _("Close the panel (Escape)"));
    g_signal_connect(x, "clicked", G_CALLBACK(on_panel_close), NULL);
    gtk_box_pack_start(GTK_BOX(h), x, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(g_panel), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(g_panel), h, FALSE, FALSE, 0);
    g_panel_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(g_panel_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(g_panel_view), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(g_panel_view), 8);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(g_panel_view), GTK_WRAP_WORD_CHAR);
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_panel_view));
    gtk_text_buffer_create_tag(b, "link", "underline", PANGO_UNDERLINE_SINGLE, NULL);
    g_signal_connect(g_panel_view, "button-release-event", G_CALLBACK(on_panel_click), NULL);
    g_signal_connect(g_panel_view, "motion-notify-event", G_CALLBACK(on_panel_motion), NULL);
    g_signal_connect(g_panel_view, "key-press-event", G_CALLBACK(on_panel_key), NULL);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), 140);
    gtk_container_add(GTK_CONTAINER(sw), g_panel_view);
    gtk_box_pack_start(GTK_BOX(g_panel), sw, TRUE, TRUE, 0);
    gtk_widget_show_all(g_panel);
    gtk_widget_hide(g_panel_stop);
    gtk_widget_set_no_show_all(g_panel_stop, TRUE);
    gtk_widget_hide(g_panel);
    gtk_widget_set_no_show_all(g_panel, TRUE);
    return g_panel;
}

static void a_none(GSimpleAction *a, GVariant *p, gpointer u) {
    (void)a; (void)p; (void)u;
}

static GActionEntry win_actions[] = {
    { "new", a_new, NULL, NULL, NULL, {0} },
    { "open", a_open, NULL, NULL, NULL, {0} },
    { "open-recent", a_open_recent, "s", NULL, NULL, {0} },
    { "save", a_save, NULL, NULL, NULL, {0} },
    { "save-as", a_save_as, NULL, NULL, NULL, {0} },
    { "close", a_close, NULL, NULL, NULL, {0} },
    { "root", a_root, NULL, NULL, NULL, {0} },
    { "undo", a_undo, NULL, NULL, NULL, {0} },
    { "redo", a_redo, NULL, NULL, NULL, {0} },
    { "find", a_find, NULL, NULL, NULL, {0} },
    { "replace", a_replace, NULL, NULL, NULL, {0} },
    { "find-next", a_find_next, NULL, NULL, NULL, {0} },
    { "find-prev", a_find_prev, NULL, NULL, NULL, {0} },
    { "goto", a_goto, NULL, NULL, NULL, {0} },
    { "comment", a_comment, NULL, NULL, NULL, {0} },
    { "view", a_view, NULL, NULL, NULL, {0} },
    { "prefs", a_prefs, NULL, NULL, NULL, {0} },
    { "help", a_help, NULL, NULL, NULL, {0} },
    { "about", a_about, NULL, NULL, NULL, {0} },
    { "quit", a_quit, NULL, NULL, NULL, {0} },
    { "none", a_none, NULL, NULL, NULL, {0} },
    { "tool", a_tool, "s", NULL, NULL, {0} },
    { "check", a_check, NULL, NULL, NULL, {0} },
    { "format", a_format, NULL, NULL, NULL, {0} },
    { "panel", a_panel, NULL, "false", NULL, {0} },
    { "tools-folder", a_tools_folder, NULL, NULL, NULL, {0} },
    { "tools-reload", a_tools_reload, NULL, NULL, NULL, {0} },
};

static void act(const char *name) {
    g_action_group_activate_action(G_ACTION_GROUP(g_win), name, NULL);
}

static void act_enable(const char *name, gboolean on) {
    GAction *a = g_action_map_lookup_action(G_ACTION_MAP(g_win), name);
    if (a) g_simple_action_set_enabled(G_SIMPLE_ACTION(a), on);
}

static void add_toggle(const char *name, gboolean *opt) {
    GSimpleAction *a = g_simple_action_new_stateful(name, NULL, g_variant_new_boolean(*opt));
    g_signal_connect(a, "activate", G_CALLBACK(a_toggle), opt);
    g_action_map_add_action(G_ACTION_MAP(g_win), G_ACTION(a));
    g_object_unref(a);
}

/* ---------- window ---------- */

static void on_win_active(void) {
    if (gtk_window_is_active(GTK_WINDOW(g_win))) chg_fade_start(cur());
}

/* back from iconified or another desktop: the changes kept for then */
static gboolean on_win_state(GtkWidget *w, GdkEventWindowState *ev, gpointer u) {
    (void)w; (void)u;
    if (ev->changed_mask & (GDK_WINDOW_STATE_ICONIFIED | GDK_WINDOW_STATE_WITHDRAWN))
        follow_due_check(cur());
    return FALSE;
}

/* The window is gone: quit, whatever else would keep the process up */
static void on_win_destroy(GtkWidget *w, gpointer u) {
    (void)w; (void)u;
    g_win = NULL;
    g_application_quit(G_APPLICATION(g_app));
}

static void on_switch_page(GtkNotebook *nb, GtkWidget *page, guint n, gpointer u) {
    (void)nb; (void)n; (void)u;
    Doc *d = doc_of(page);
    if (!d) return;
    /* run after the switch: cur() is the new page then */
    follow_due_check(d);
    title_update();
    status_update();
    chg_fade_start(d);
    act_enable("root", d->file && can_root());
    syntax_state_sync();
    view_button_sync();
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(f_rev))) {
        find_clear_marks(f_doc);
        f_doc = NULL;
        f_dirty = TRUE;
        if (!f_idle) f_idle = g_idle_add(find_refresh_idle, NULL);
    }
}

static void on_page_count(GtkNotebook *nb, GtkWidget *w, guint n, gpointer u) {
    (void)nb; (void)w; (void)n; (void)u;
    nb_tabs_update();
}

static gboolean on_delete(GtkWidget *w, GdkEvent *ev, gpointer u) {
    (void)w; (void)ev; (void)u;
    win_size_save();
    session_save();
    if (close_all()) return FALSE;
    if (!gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb))) doc_new();
    return TRUE;
}

static gboolean on_win_key(GtkWidget *w, GdkEventKey *ev, gpointer u) {
    (void)w; (void)u;
    GdkModifierType mods = ev->state & gtk_accelerator_get_default_mod_mask();
    GtkNotebook *nb = GTK_NOTEBOOK(g_nb);
    int n = gtk_notebook_get_n_pages(nb), c = gtk_notebook_get_current_page(nb);
    if (mods == GDK_CONTROL_MASK && ev->keyval == GDK_KEY_Tab) {
        gtk_notebook_set_current_page(nb, (c + 1) % n);
        return TRUE;
    }
    if (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && ev->keyval == GDK_KEY_ISO_Left_Tab) {
        gtk_notebook_set_current_page(nb, (c + n - 1) % n);
        return TRUE;
    }
    if (mods == GDK_MOD1_MASK && ev->keyval >= GDK_KEY_1 && ev->keyval <= GDK_KEY_9) {
        int i = ev->keyval - GDK_KEY_1;
        if (i < n) gtk_notebook_set_current_page(nb, i);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Escape && !mods
        && gtk_revealer_get_reveal_child(GTK_REVEALER(f_rev))) {
        find_hide();
        return TRUE;
    }
    return FALSE;
}

static void on_goto_activate(GtkEntry *e, gpointer u) {
    (void)u;
    Doc *d = cur();
    int line = 0, col = 0;
    if (d && sscanf(gtk_entry_get_text(e), "%d:%d", &line, &col) >= 1 && line > 0) {
        goto_line(d, line, col);
        gtk_popover_popdown(GTK_POPOVER(g_goto_pop));
        gtk_widget_grab_focus(d->view);
    }
}

static void on_pos_clicked(GtkButton *b, gpointer u) {
    (void)b; (void)u;
    act("goto");
}

static GtkWidget *icon_button(const char *icon, const char *tip, const char *action) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(b, tip);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    return b;
}

static GtkWidget *status_label(void) {
    GtkWidget *l = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    return l;
}

static GtkWidget *find_bar_build(void) {
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 4);
    gtk_grid_set_column_spacing(GTK_GRID(g), 6);
    gtk_container_set_border_width(GTK_CONTAINER(g), 4);
    gtk_widget_set_name(g, "findbar");

    f_entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(f_entry), _("Find"));
    gtk_widget_set_hexpand(f_entry, TRUE);
    g_signal_connect(f_entry, "search-changed", G_CALLBACK(on_find_changed), NULL);
    g_signal_connect(f_entry, "key-press-event", G_CALLBACK(on_find_key), NULL);
    gtk_grid_attach(GTK_GRID(g), f_entry, 0, 0, 1, 1);

    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(nav), "linked");
    gtk_box_pack_start(GTK_BOX(nav),
        icon_button("go-up-symbolic", _("Previous match (Shift+Enter)"), "win.find-prev"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav),
        icon_button("go-down-symbolic", _("Next match (Enter)"), "win.find-next"), FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g), nav, 1, 0, 1, 1);

    f_case = gtk_check_button_new_with_mnemonic(_("_Match case"));
    g_signal_connect(f_case, "toggled", G_CALLBACK(on_find_toggled), NULL);
    gtk_grid_attach(GTK_GRID(g), f_case, 2, 0, 1, 1);
    f_regex = gtk_check_button_new_with_mnemonic(_("Re_gular expression"));
    g_signal_connect(f_regex, "toggled", G_CALLBACK(on_find_toggled), NULL);
    gtk_grid_attach(GTK_GRID(g), f_regex, 3, 0, 1, 1);
    /* Alt+M / Alt+G toggle them while typing stays in the entry */
    gtk_widget_set_can_focus(f_case, FALSE);
    gtk_widget_set_can_focus(f_regex, FALSE);
    f_count = status_label();
    gtk_label_set_width_chars(GTK_LABEL(f_count), 14);
    gtk_grid_attach(GTK_GRID(g), f_count, 4, 0, 1, 1);
    GtkWidget *x = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_button_set_relief(GTK_BUTTON(x), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(x, _("Close (Escape)"));
    g_signal_connect_swapped(x, "clicked", G_CALLBACK(find_hide), NULL);
    gtk_grid_attach(GTK_GRID(g), x, 5, 0, 1, 1);

    f_repl_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    f_repl = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(f_repl), _("Replace with"));
    gtk_widget_set_hexpand(f_repl, TRUE);
    g_signal_connect(f_repl, "activate", G_CALLBACK(on_replace), NULL);
    g_signal_connect(f_repl, "key-press-event", G_CALLBACK(on_repl_key), NULL);
    gtk_box_pack_start(GTK_BOX(f_repl_box), f_repl, TRUE, TRUE, 0);
    GtkWidget *r1 = gtk_button_new_with_mnemonic(_("_Replace"));
    g_signal_connect(r1, "clicked", G_CALLBACK(on_replace), NULL);
    gtk_box_pack_start(GTK_BOX(f_repl_box), r1, FALSE, FALSE, 0);
    GtkWidget *r2 = gtk_button_new_with_mnemonic(_("Replace _All"));
    g_signal_connect(r2, "clicked", G_CALLBACK(on_replace_all), NULL);
    gtk_box_pack_start(GTK_BOX(f_repl_box), r2, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(g), f_repl_box, 0, 1, 4, 1);
    gtk_widget_show_all(f_repl_box);   /* children shown, the row hidden */
    gtk_widget_hide(f_repl_box);
    gtk_widget_set_no_show_all(f_repl_box, TRUE);

    f_rev = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(f_rev), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_container_add(GTK_CONTAINER(f_rev), g);
    return f_rev;
}

static GMenuModel *main_menu(void) {
    /* No duplicates: settings live in Preferences, the Markdown view in
     * its header button (Ctrl+E), undo/redo in the context menu (Ctrl+Z),
     * close and quit in the tab and window buttons (Ctrl+W, Ctrl+Q);
     * their actions and shortcuts stay. */
    GMenu *m = g_menu_new(), *s;
    s = g_menu_new();
    g_menu_append(s, _("Save _As…"), "win.save-as");
    if (can_root()) g_menu_append(s, _("Edit as _Root"), "win.root");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_menu_append(s, _("_Find…"), "win.find");
    g_menu_append(s, _("Find and Re_place…"), "win.replace");
    g_menu_append(s, _("_Go to Line…"), "win.goto");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_menu_append(s, _("Toggle _Comment"), "win.comment");
    g_tools_menu = g_menu_new();
    g_menu_append_submenu(s, _("_Tools"), G_MENU_MODEL(g_tools_menu));
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_menu_append(s, _("_Preferences…"), "win.prefs");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    s = g_menu_new();
    g_menu_append(s, _("_Help"), "win.help");
    g_menu_append(s, _("_About"), "win.about");
    g_menu_append_section(m, NULL, G_MENU_MODEL(s));
    g_object_unref(s);
    return G_MENU_MODEL(m);
}

static void win_build(void) {
    syn_index();
    g_font_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(g_font_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    font_apply();

    g_win = gtk_application_window_new(g_app);
    gtk_widget_set_name(g_win, "cocon-edit");
    gtk_window_set_title(GTK_WINDOW(g_win), _("Cocon Edit"));
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "cocon-edit");
    gtk_window_set_default_size(GTK_WINDOW(g_win), s_width, s_height);
    g_signal_connect(g_win, "delete-event", G_CALLBACK(on_delete), NULL);
    g_signal_connect(g_win, "key-press-event", G_CALLBACK(on_win_key), NULL);

    g_action_map_add_action_entries(G_ACTION_MAP(g_win), win_actions,
        G_N_ELEMENTS(win_actions), NULL);
    act_enable("none", FALSE);
    add_toggle("wrap", &s_wrap);
    add_toggle("line-numbers", &s_lnum);
    add_toggle("spaces", &s_spaces);
    gchar tws[8];
    g_snprintf(tws, sizeof tws, "%d", s_tabw);
    GSimpleAction *tw = g_simple_action_new_stateful("tab-width", G_VARIANT_TYPE_STRING,
        g_variant_new_string(tws));
    g_signal_connect(tw, "activate", G_CALLBACK(a_tab_width), NULL);
    g_action_map_add_action(G_ACTION_MAP(g_win), G_ACTION(tw));
    g_object_unref(tw);
    GSimpleAction *oa = g_simple_action_new_stateful("outline", NULL, g_variant_new_boolean(s_outline));
    g_signal_connect(oa, "activate", G_CALLBACK(a_outline), NULL);
    g_action_map_add_action(G_ACTION_MAP(g_win), G_ACTION(oa));
    g_object_unref(oa);
    GSimpleAction *sa = g_simple_action_new_stateful("syntax", G_VARIANT_TYPE_STRING,
        g_variant_new_string(""));
    g_signal_connect(sa, "activate", G_CALLBACK(a_syntax), NULL);
    g_action_map_add_action(G_ACTION_MAP(g_win), G_ACTION(sa));
    g_object_unref(sa);

    static const struct { const char *a; const char *k[3]; } accels[] = {
        { "win.new", { "<Control>n", "<Control>t", NULL } },
        { "win.open", { "<Control>o", NULL } },
        { "win.save", { "<Control>s", NULL } },
        { "win.save-as", { "<Control><Shift>s", NULL } },
        { "win.close", { "<Control>w", NULL } },
        { "win.quit", { "<Control>q", NULL } },
        { "win.undo", { "<Control>z", NULL } },
        { "win.redo", { "<Control><Shift>z", "<Control>y", NULL } },
        { "win.find", { "<Control>f", NULL } },
        { "win.replace", { "<Control>h", NULL } },
        { "win.find-next", { "<Control>g", "F3", NULL } },
        { "win.find-prev", { "<Control><Shift>g", "<Shift>F3", NULL } },
        { "win.goto", { "<Control>l", NULL } },
        { "win.comment", { "<Control>slash", NULL } },
        { "win.view", { "<Control>e", NULL } },
        { "win.outline", { "F9", NULL } },
        { "win.check", { "F7", NULL } },
        { "win.format", { "<Shift>F7", NULL } },
        { "win.panel", { "F8", NULL } },
        { "win.help", { "F1", NULL } },
    };
    for (guint i = 0; i < G_N_ELEMENTS(accels); i++)
        gtk_application_set_accels_for_action(g_app, accels[i].a, accels[i].k);
    tools_scan();

    /* header bar: new, open + recent | save, menu */
    g_hb = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(g_hb), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(g_win), g_hb);
    GtkWidget *open = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(open), "linked");
    GtkWidget *ob = gtk_button_new_with_mnemonic(_("_Open"));
    gtk_widget_set_tooltip_text(ob, _("Open a file (Ctrl+O)"));
    gtk_actionable_set_action_name(GTK_ACTIONABLE(ob), "win.open");
    gtk_box_pack_start(GTK_BOX(open), ob, FALSE, FALSE, 0);
    GtkWidget *rb = gtk_menu_button_new();
    gtk_widget_set_tooltip_text(rb, _("Recent files"));
    g_recent_menu = g_menu_new();
    recent_menu_fill();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(rb), G_MENU_MODEL(g_recent_menu));
    gtk_box_pack_start(GTK_BOX(open), rb, FALSE, FALSE, 0);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(g_hb), open);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(g_hb),
        icon_button("tab-new-symbolic", _("New tab (Ctrl+N)"), "win.new"));
    GtkWidget *mb = gtk_menu_button_new();
    gtk_button_set_image(GTK_BUTTON(mb),
        gtk_image_new_from_icon_name("open-menu-symbolic", GTK_ICON_SIZE_BUTTON));
    GMenuModel *menu = main_menu();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(mb), menu);
    g_object_unref(menu);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(g_hb), mb);
    g_viewbtn = gtk_button_new_with_mnemonic(_("_View"));
    gtk_widget_set_tooltip_text(g_viewbtn, _("Markdown view or source (Ctrl+E)"));
    gtk_actionable_set_action_name(GTK_ACTIONABLE(g_viewbtn), "win.view");
    gtk_widget_set_no_show_all(g_viewbtn, TRUE);
    GtkWidget *sb = gtk_button_new_with_mnemonic(_("_Save"));
    gtk_widget_set_tooltip_text(sb, _("Save (Ctrl+S)"));
    gtk_actionable_set_action_name(GTK_ACTIONABLE(sb), "win.save");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(g_hb), sb);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(g_hb), g_viewbtn);

    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(g_win), v);
    g_nb = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(g_nb), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(g_nb), FALSE);
    g_signal_connect_after(g_nb, "switch-page", G_CALLBACK(on_switch_page), NULL);
    g_signal_connect_swapped(g_win, "notify::is-active", G_CALLBACK(on_win_active), NULL);
    g_signal_connect(g_win, "window-state-event", G_CALLBACK(on_win_state), NULL);
    g_signal_connect(g_win, "destroy", G_CALLBACK(on_win_destroy), NULL);
    g_signal_connect(g_nb, "page-added", G_CALLBACK(on_page_count), NULL);
    g_signal_connect(g_nb, "page-removed", G_CALLBACK(on_page_count), NULL);
    gtk_box_pack_start(GTK_BOX(v), g_nb, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(v), panel_build(), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), find_bar_build(), FALSE, FALSE, 0);

    /* status bar */
    GtkWidget *st = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_name(st, "statusbar");
    gtk_widget_set_margin_start(st, 8);
    gtk_widget_set_margin_end(st, 8);
    g_st_msg = status_label();
    gtk_label_set_ellipsize(GTK_LABEL(g_st_msg), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(st), g_st_msg, TRUE, TRUE, 0);
    gtk_label_set_xalign(GTK_LABEL(g_st_msg), 0);
    g_st_ovr = status_label();
    g_st_eol = status_label();
    g_st_enc = status_label();
    g_st_tab = status_label();
    g_pos = gtk_button_new_with_label("");
    gtk_button_set_relief(GTK_BUTTON(g_pos), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(g_pos, FALSE);
    gtk_widget_set_tooltip_text(g_pos, _("Go to line (Ctrl+L)"));
    g_signal_connect(g_pos, "clicked", G_CALLBACK(on_pos_clicked), NULL);
    gtk_box_pack_end(GTK_BOX(st), g_st_ovr, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(st), g_st_eol, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(st), g_st_enc, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(st), g_st_tab, FALSE, FALSE, 0);
    g_st_syn = gtk_menu_button_new();
    gtk_button_set_relief(GTK_BUTTON(g_st_syn), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(g_st_syn, FALSE);
    gtk_widget_set_tooltip_text(g_st_syn, _("Syntax highlighting"));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(g_st_syn), syntax_picker(g_st_syn));
    gtk_button_set_label(GTK_BUTTON(g_st_syn), _("Plain Text"));
    gtk_box_pack_end(GTK_BOX(st), g_st_syn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(st), g_pos, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), st, FALSE, FALSE, 0);

    g_goto_pop = gtk_popover_new(g_pos);
    GtkWidget *gb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(gb), 6);
    gtk_box_pack_start(GTK_BOX(gb), gtk_label_new_with_mnemonic(_("_Line")), FALSE, FALSE, 0);
    g_goto_entry = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(g_goto_entry), 10);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_goto_entry), _("line:col"));
    g_signal_connect(g_goto_entry, "activate", G_CALLBACK(on_goto_activate), NULL);
    gtk_box_pack_start(GTK_BOX(gb), g_goto_entry, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(g_goto_pop), gb);
    gtk_widget_show_all(gb);

    f_matches = g_array_new(FALSE, FALSE, sizeof(Match));
    gtk_widget_show_all(v);
    gtk_widget_show_all(g_hb);
}

/* ---------- command line ---------- */

/* FILE, or FILE:LINE[:COL] when FILE alone does not exist */
static GFile *arg_file(GApplicationCommandLine *cl, const char *arg, int *line, int *col) {
    *line = *col = 0;
    GFile *f = g_application_command_line_create_file_for_arg(cl, arg);
    if (g_file_query_exists(f, NULL)) return f;
    gchar *s = g_strdup(arg);
    int num[2], n = 0;
    while (n < 2) {
        char *c = strrchr(s, ':');
        if (!c || !c[1] || strspn(c + 1, "0123456789") != strlen(c + 1)) break;
        num[n++] = atoi(c + 1);
        *c = 0;
    }
    if (n && *s) {
        GFile *g = g_application_command_line_create_file_for_arg(cl, s);
        if (g_file_query_exists(g, NULL)) {
            g_object_unref(f);
            f = g;
            *line = num[n - 1];
            *col = n == 2 ? num[0] : 0;
        } else
            g_object_unref(g);
    }
    g_free(s);
    return f;
}

static gint on_cmdline(GApplication *app, GApplicationCommandLine *cl, gpointer u) {
    (void)app; (void)u;
    int argc;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    gboolean ro = FALSE, opts = TRUE;
    for (int i = 1; i < argc && opts; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            g_application_command_line_print(cl,
                "Usage: cocon-edit [-r] [-v] [FILE[:LINE[:COL]]]...\n"
                "  -r   open read only\n"
                "  -v   open Markdown files in the viewer\n");
            g_strfreev(argv);
            return 0;
        }
    }
    gboolean fresh = g_win == NULL;
    if (fresh) win_build();
    int opened = 0;
    for (int i = 1; i < argc; i++) {
        if (opts && !strcmp(argv[i], "--")) { opts = FALSE; continue; }
        if (opts && !strcmp(argv[i], "-r")) { ro = TRUE; continue; }
        if (opts && !strcmp(argv[i], "-v")) { g_view_arg = TRUE; continue; }
        int line, col;
        GFile *f = arg_file(cl, argv[i], &line, &col);
        open_file(f, line, col, ro || g_readonly_arg);
        g_object_unref(f);
        opened++;
    }
    g_view_arg = FALSE;
    if (fresh && !opened && s_session) opened = session_restore();
    if (!gtk_notebook_get_n_pages(GTK_NOTEBOOK(g_nb))) doc_new();
    title_update();
    status_update();
    view_button_sync();
    gtk_window_present(GTK_WINDOW(g_win));
    Doc *d = cur();
    if (d) gtk_widget_grab_focus(d->view);
    (void)opened;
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

    g_conf = g_build_filename(g_get_user_config_dir(), "cocon", "edit.conf", NULL);
    conf_load();
    g_app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g_app, "command-line", G_CALLBACK(on_cmdline), NULL);
    int st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    g_free(g_conf);
    return st;
}
