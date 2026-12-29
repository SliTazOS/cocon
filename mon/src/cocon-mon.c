/* cocon-mon — SliTaz system monitor (GTK3).
 *
 * A friendly live view of the machine: four cards with 60 s graphs
 * (processor, memory, network, disks) in a 2x2 grid, and a second page
 * with the process list that can be searched, sorted and used to end a
 * process. Everything is read from /proc and /sys once per second (the
 * processes only while their page shows), graphs are drawn with cairo:
 * no libgtop, no wnck, gtk+3 only.
 *
 * Usage:
 *   cocon-mon            open the monitor (single instance, re-raises)
 *
 * Build: see src/Makefile. Runtime deps: gtk+3 only.
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <gio/gdesktopappinfo.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-mon"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID   "org.slitaz.cocon.mon"
#define HIST     60      /* samples kept per graph (1 per second) */
#define TICK_MS  1000

/* ---------- cards: value, legend, graph ---------- */

typedef struct {
    GtkWidget *value, *sub, *area;
    double a[HIST], b[HIST]; /* two series max (b unused when !two) */
    int n;
    gboolean two;
    double fixed_max;        /* 100 for percents, 0 = auto scale (rates) */
    double floor_max;        /* smallest auto scale, avoids a jumpy graph */
    GdkRGBA ca, cb;
} Card;

static Card c_cpu, c_mem, c_net, c_disk;

/* ---------- process list ---------- */

/* Tree: one top row per group (an application found through its .desktop,
 * else a program name) and per user, its processes as children. Children
 * stay hidden while the group holds one process: a lone program is one row. */
enum {
    COL_PID,     /* 0 on a group of several processes */
    COL_NAME, COL_ICON, COL_USER, COL_CPU, COL_MEM, COL_UID, COL_KTHREAD,
    COL_COUNT,   /* processes in the group on top rows, 0 on children */
    COL_FIND,    /* casefolded text the search matches */
    COL_TIP,     /* tooltip, escaped markup */
    N_COLS
};

/* Live counters stay out of the model: a row is only written when what it
 * shows changes, so idle processes cost no filter/sort work. */
typedef struct {
    GtkTreeIter it;
    char *key;            /* "uid:app-id" or "uid:program" */
    guint gen;
    int count, pid;       /* shown */
    double cpu;
    guint64 mem;
    int n, last_pid;      /* summed during a tick */
    double n_cpu;
    guint64 n_mem;
} Group;

typedef struct {
    GtkTreeIter it;
    Group *grp;
    char comm[16];        /* an exec() changes it: the process moves group */
    char *exe;            /* /proc/pid/exe target, NULL when not readable */
    uid_t uid;
    guint gen;
    guint64 ticks, mem;
    double cpu;
} Proc;

static GtkApplication *g_app;
static GtkWidget *g_win, *g_stack, *g_view, *g_search, *g_all, *g_end;
static GtkTreeStore *g_store;
static GtkTreeModel *g_filter, *g_sort;
static GHashTable *g_rows;   /* pid -> Proc* */
static GHashTable *g_groups; /* key -> Group* */
static GHashTable *g_apps;   /* lowercase exe, id or wm class -> GAppInfo* */
static GIcon *g_generic;     /* programs without a .desktop */
static char *g_query;        /* casefolded search text */
static GHashTable *g_users;  /* uid -> user name */
static guint g_gen;
static uid_t g_uid;
static char *g_temp_path;    /* best CPU thermal zone, NULL if none */

/* previous counters for the rates */
static guint64 p_total, p_idle, p_rx, p_tx, p_rd, p_wr;
static guint64 p_ptotal; /* CPU total at the last process scan */
static gint64 p_time;

static gboolean dbg(void) {
    return getenv("COCON_MON_DEBUG") != NULL;
}

/* ---------- /proc readers ---------- */

static gboolean read_cpu(guint64 *total, guint64 *idle) {
    FILE *f = fopen("/proc/stat", "r");
    guint64 v[8] = { 0 };
    int n = 0;
    if (!f)
        return FALSE;
    n = fscanf(f, "cpu %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
               " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
               " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
               " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT,
               &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    fclose(f);
    if (n < 4)
        return FALSE;
    *total = v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7];
    *idle = v[3] + v[4]; /* idle + iowait */
    return TRUE;
}

typedef struct { guint64 total, used, swap_total, swap_free; } Mem;

/* Used RAM as free(1) counts it: total - free - buffers - cache, cache
 * being Cached + SReclaimable. Total - MemAvailable says more (the
 * kernel keeps its reserves out of it): 2 GiB where free says 1.4. */
static void read_mem(Mem *m) {
    FILE *f = fopen("/proc/meminfo", "r");
    char line[128];
    guint64 kb, fr = 0, cache = 0;
    memset(m, 0, sizeof(*m));
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemTotal: %" G_GUINT64_FORMAT, &kb) == 1)
            m->total = kb * 1024;
        else if (sscanf(line, "MemFree: %" G_GUINT64_FORMAT, &kb) == 1)
            fr += kb * 1024;
        else if (sscanf(line, "Buffers: %" G_GUINT64_FORMAT, &kb) == 1
                 || sscanf(line, "Cached: %" G_GUINT64_FORMAT, &kb) == 1
                 || sscanf(line, "SReclaimable: %" G_GUINT64_FORMAT, &kb) == 1)
            cache += kb * 1024;
        else if (sscanf(line, "SwapTotal: %" G_GUINT64_FORMAT, &kb) == 1)
            m->swap_total = kb * 1024;
        else if (sscanf(line, "SwapFree: %" G_GUINT64_FORMAT, &kb) == 1)
            m->swap_free = kb * 1024;
    }
    fclose(f);
    m->used = m->total > fr + cache ? m->total - fr - cache : 0;
}

/* Sum of all interfaces but loopback. */
static void read_net(guint64 *rx, guint64 *tx) {
    FILE *f = fopen("/proc/net/dev", "r");
    char line[512];
    *rx = *tx = 0;
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        char *colon = strchr(line, ':');
        char *name = line;
        guint64 r, t;
        if (!colon)
            continue;
        *colon = '\0';
        while (*name == ' ')
            name++;
        if (strcmp(name, "lo") == 0)
            continue;
        if (sscanf(colon + 1, "%" G_GUINT64_FORMAT " %*u %*u %*u %*u %*u %*u %*u %"
                   G_GUINT64_FORMAT, &r, &t) == 2) {
            *rx += r;
            *tx += t;
        }
    }
    fclose(f);
}

/* Whole disks only (partitions would count twice): names present in
 * /sys/block, minus the virtual ones. Bytes = sectors * 512. */
static void read_disk(guint64 *rd, guint64 *wr) {
    FILE *f = fopen("/proc/diskstats", "r");
    char line[512], name[64], path[128];
    guint64 sr, sw;
    *rd = *wr = 0;
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, " %*u %*u %63s %*u %*u %" G_GUINT64_FORMAT
                   " %*u %*u %*u %" G_GUINT64_FORMAT, name, &sr, &sw) != 3)
            continue;
        if (g_str_has_prefix(name, "loop") || g_str_has_prefix(name, "ram") ||
            g_str_has_prefix(name, "zram") || g_str_has_prefix(name, "dm-") ||
            g_str_has_prefix(name, "sr") || g_str_has_prefix(name, "md"))
            continue;
        g_snprintf(path, sizeof(path), "/sys/block/%s", name);
        if (!g_file_test(path, G_FILE_TEST_IS_DIR))
            continue;
        *rd += sr * 512;
        *wr += sw * 512;
    }
    fclose(f);
}

/* Package temperature first (x86_pkg_temp), else the ACPI zone. */
static void find_temp(void) {
    static const char *pref[] = { "x86_pkg_temp", "TCPU", "acpitz", NULL };
    for (int p = 0; pref[p] && !g_temp_path; p++) {
        for (int i = 0; i < 32; i++) {
            char path[96], *type = NULL;
            g_snprintf(path, sizeof(path), "/sys/class/thermal/thermal_zone%d/type", i);
            if (!g_file_get_contents(path, &type, NULL, NULL))
                continue;
            g_strstrip(type);
            if (strcmp(type, pref[p]) == 0)
                g_temp_path = g_strdup_printf("/sys/class/thermal/thermal_zone%d/temp", i);
            g_free(type);
            if (g_temp_path)
                break;
        }
    }
}

static int read_temp(void) {
    char *s = NULL;
    int t = -1;
    if (g_temp_path && g_file_get_contents(g_temp_path, &s, NULL, NULL)) {
        t = atoi(s) / 1000;
        g_free(s);
    }
    return t;
}

/* ---------- formatting ---------- */

static char *fmt_rate(double bytes) {
    char *sz = g_format_size((guint64)bytes);
    char *s = g_strdup_printf(_("%s/s"), sz);
    g_free(sz);
    return s;
}

static char *legend(const GdkRGBA *c, const char *text) {
    return g_markup_printf_escaped("<span foreground=\"#%02x%02x%02x\">●</span> %s",
                                   (int)(c->red * 255), (int)(c->green * 255),
                                   (int)(c->blue * 255), text);
}

/* ---------- graphs ---------- */

static void card_push(Card *c, double a, double b) {
    memmove(c->a, c->a + 1, (HIST - 1) * sizeof(double));
    memmove(c->b, c->b + 1, (HIST - 1) * sizeof(double));
    c->a[HIST - 1] = a;
    c->b[HIST - 1] = b;
    if (c->n < HIST)
        c->n++;
    gtk_widget_queue_draw(c->area);
}

/* Auto scale rounded up to 1, 2 or 5 x 10^k. */
static double nice_max(const Card *c) {
    double m = c->floor_max, k = 1;
    for (int i = HIST - c->n; i < HIST; i++) {
        if (c->a[i] > m) m = c->a[i];
        if (c->two && c->b[i] > m) m = c->b[i];
    }
    while (k * 10 <= m)
        k *= 10;
    return m <= k ? k : m <= 2 * k ? 2 * k : m <= 5 * k ? 5 * k : 10 * k;
}

static void plot(cairo_t *cr, const Card *c, const double *v, const GdkRGBA *col,
                 int w, int h, double max) {
    int i0 = HIST - c->n;
    if (c->n < 2)
        return;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = i0; i < HIST; i++) {
            double x = (double)w * i / (HIST - 1);
            double y = h - 1 - MIN(v[i] / max, 1.0) * (h - 2);
            if (i == i0) {
                if (pass == 0)
                    cairo_move_to(cr, x, h);
                else
                    cairo_move_to(cr, x, y);
            }
            cairo_line_to(cr, x, y);
        }
        if (pass == 0) {
            cairo_line_to(cr, w, h);
            cairo_close_path(cr);
            cairo_set_source_rgba(cr, col->red, col->green, col->blue, 0.18);
            cairo_fill(cr);
        } else {
            cairo_set_source_rgba(cr, col->red, col->green, col->blue, 1.0);
            cairo_set_line_width(cr, 1.6);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_stroke(cr);
        }
    }
}

static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    Card *c = data;
    int W = gtk_widget_get_allocated_width(w);
    int H = gtk_widget_get_allocated_height(w);
    GdkRGBA fg;
    double max = c->fixed_max > 0 ? c->fixed_max : nice_max(c);

    gtk_style_context_get_color(gtk_widget_get_style_context(w),
                                gtk_widget_get_state_flags(w), &fg);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.08);
    cairo_set_line_width(cr, 1);
    for (int i = 1; i < 4; i++) {
        double y = (int)(H * i / 4) + 0.5;
        cairo_move_to(cr, 0, y);
        cairo_line_to(cr, W, y);
    }
    cairo_stroke(cr);

    plot(cr, c, c->a, &c->ca, W, H, max);
    if (c->two)
        plot(cr, c, c->b, &c->cb, W, H, max);

    /* Scale of the auto graphs, top left. */
    if (c->fixed_max <= 0) {
        char *s = fmt_rate(max);
        PangoLayout *pl = gtk_widget_create_pango_layout(w, s);
        PangoAttrList *al = pango_attr_list_new();
        pango_attr_list_insert(al, pango_attr_scale_new(0.75));
        pango_layout_set_attributes(pl, al);
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.5);
        cairo_move_to(cr, 3, 1);
        pango_cairo_show_layout(cr, pl);
        pango_attr_list_unref(al);
        g_object_unref(pl);
        g_free(s);
    }
    return FALSE;
}

static GtkWidget *card_new(Card *c, const char *title, const char *ca,
                           const char *cb, double fixed_max, double floor_max) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *t = gtk_label_new(title);

    gdk_rgba_parse(&c->ca, ca);
    c->two = cb != NULL;
    if (cb)
        gdk_rgba_parse(&c->cb, cb);
    c->fixed_max = fixed_max;
    c->floor_max = floor_max;

    gtk_style_context_add_class(gtk_widget_get_style_context(box), "card");
    gtk_style_context_add_class(gtk_widget_get_style_context(t), "card-title");
    gtk_label_set_xalign(GTK_LABEL(t), 0);

    c->value = gtk_label_new("…");
    gtk_style_context_add_class(gtk_widget_get_style_context(c->value), "card-value");
    gtk_label_set_xalign(GTK_LABEL(c->value), 1);

    gtk_box_pack_start(GTK_BOX(head), t, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(head), c->value, FALSE, FALSE, 0);

    c->area = gtk_drawing_area_new();
    gtk_widget_set_size_request(c->area, 240, 100);
    g_signal_connect(c->area, "draw", G_CALLBACK(on_draw), c);

    c->sub = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(c->sub), "card-sub");
    gtk_label_set_xalign(GTK_LABEL(c->sub), 0);
    gtk_label_set_ellipsize(GTK_LABEL(c->sub), PANGO_ELLIPSIZE_END);

    gtk_box_pack_start(GTK_BOX(box), head, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), c->area, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), c->sub, FALSE, FALSE, 0);
    return box;
}

/* ---------- applications ---------- */

/* Interpreters and wrappers say nothing about the app they run. */
static gboolean is_wrapper(const char *exe) {
    static const char *w[] = { "sh", "ash", "bash", "env", "sudo", "doas", "su",
        "python", "python2", "python3", "perl", "lua", "ruby", "tclsh", "wish", NULL };
    for (int i = 0; w[i]; i++)
        if (strcmp(exe, w[i]) == 0)
            return TRUE;
    return FALSE;
}

static void app_add(const char *key, GAppInfo *ai) {
    GAppInfo *old;
    char *k;
    if (!key || !*key)
        return;
    k = g_ascii_strdown(key, -1);
    old = g_hash_table_lookup(g_apps, k);
    /* A menu entry wins over a hidden one (NoDisplay helpers). */
    if (old && (g_app_info_should_show(old) || !g_app_info_should_show(ai))) {
        g_free(k);
        return;
    }
    g_hash_table_replace(g_apps, k, g_object_ref(ai));
}

/* Index every .desktop by Exec basename, desktop id and StartupWMClass. */
static gboolean steal_word(gpointer key, gpointer value, gpointer data) {
    (void)data;
    g_hash_table_insert(g_apps, key, value);
    return TRUE;
}

static void load_apps(void) {
    GList *all = g_app_info_get_all();
    GHashTable *words;
    g_apps = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
    for (GList *l = all; l; l = l->next) {
        GAppInfo *ai = l->data;
        const char *exe = g_app_info_get_executable(ai);
        const char *id = g_app_info_get_id(ai);
        /* A hidden entry (URL handler, --prefs launcher) only owns its id. */
        if (exe && g_app_info_should_show(ai)) {
            char *b = g_path_get_basename(exe);
            if (!is_wrapper(b))
                app_add(b, ai);
            g_free(b);
        }
        if (id && g_str_has_suffix(id, ".desktop")) {
            char *b = g_strndup(id, strlen(id) - 8);
            app_add(b, ai);
            g_free(b);
        }
        if (G_IS_DESKTOP_APP_INFO(ai))
            app_add(g_desktop_app_info_get_startup_wm_class(G_DESKTOP_APP_INFO(ai)), ai);
    }
    /* Last resort, never overriding: first word of a menu entry Name=,
     * lowercase ("Firefox Web Browser" for a firefox-official launcher
     * script). Same word: the shortest id wins (firefox-official over
     * firefox-official-private). */
    words = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
    for (GList *l = all; l; l = l->next) {
        GAppInfo *ai = l->data, *old;
        char *raw, *w;
        if (!g_app_info_should_show(ai) || !G_IS_DESKTOP_APP_INFO(ai))
            continue;
        /* Untranslated Name=: "Navigateur Web Firefox" says nothing. */
        raw = g_desktop_app_info_get_string(G_DESKTOP_APP_INFO(ai), "Name");
        if (!raw)
            continue;
        w = g_ascii_strdown(raw, -1);
        g_free(raw);
        w[strcspn(w, " ")] = '\0';
        old = g_hash_table_lookup(words, w);
        if (strlen(w) >= 4 && !g_hash_table_contains(g_apps, w) &&
            (!old || strlen(g_app_info_get_id(ai)) < strlen(g_app_info_get_id(old))))
            g_hash_table_replace(words, g_strdup(w), g_object_ref(ai));
        g_free(w);
    }
    g_hash_table_foreach_steal(words, steal_word, NULL);
    g_hash_table_unref(words);
    g_list_free_full(all, g_object_unref);
    if (dbg())
        g_printerr("cocon-mon: %u app keys\n", g_hash_table_size(g_apps));
}

static GAppInfo *app_lookup(const char *name) {
    char *k = g_ascii_strdown(name, -1);
    GAppInfo *ai = g_hash_table_lookup(g_apps, k);
    g_free(k);
    return ai;
}

/* ---------- processes ---------- */

static const char *user_name(uid_t uid) {
    const char *n = g_hash_table_lookup(g_users, GUINT_TO_POINTER(uid));
    if (!n) {
        struct passwd *pw = getpwuid(uid);
        char *s = pw ? g_strdup(pw->pw_name) : g_strdup_printf("%u", (unsigned)uid);
        g_hash_table_insert(g_users, GUINT_TO_POINTER(uid), s);
        n = s;
    }
    return n;
}

/* Command lines can be huge (shell scripts) and are not markup. */
static char *tooltip(const char *text) {
    char *v = g_utf8_make_valid(text, -1), *s, *t;
    if (g_utf8_strlen(v, -1) > 300) {
        s = g_utf8_substring(v, 0, 300);
        t = g_strconcat(s, "…", NULL);
        g_free(s);
        g_free(v);
        v = t;
    }
    s = g_markup_escape_text(v, -1);
    g_free(v);
    return s;
}

static char *find_text(const char *a, const char *b) {
    char *s = g_strconcat(a, " ", b, NULL);
    char *v = g_utf8_make_valid(s, -1);
    char *f = g_utf8_casefold(v, -1);
    g_free(s);
    g_free(v);
    return f;
}

static void group_free(gpointer data) {
    Group *g = data;
    g_free(g->key);
    g_free(g);
}

static Group *group_get(const char *key, const char *name, GIcon *icon, uid_t uid,
                        gboolean kthread, const char *tip) {
    char *k = g_strdup_printf("%u:%s", (unsigned)uid, key);
    Group *g = g_hash_table_lookup(g_groups, k);
    char *find;
    if (g) {
        g_free(k);
        return g;
    }
    g = g_new0(Group, 1);
    g->key = k;
    find = find_text(name, key);
    gtk_tree_store_insert_with_values(g_store, &g->it, NULL, -1,
        COL_PID, 0, COL_NAME, name, COL_ICON, icon, COL_USER, user_name(uid),
        COL_CPU, 0.0, COL_MEM, (guint64)0, COL_UID, (guint)uid,
        COL_KTHREAD, kthread, COL_COUNT, 0, COL_FIND, find, COL_TIP, tip, -1);
    g_hash_table_insert(g_groups, k, g);
    g_free(find);
    return g;
}

/* Static facts of a new process: name, owner, command line, group. */
static void proc_free(gpointer data) {
    Proc *p = data;
    g_free(p->exe);
    g_free(p);
}

static Proc *proc_new(int pid, int ppid, const char *comm) {
    Proc *p = g_new0(Proc, 1);
    Proc *parent;
    char path[64], *cmd = NULL, *status = NULL, *name, *a0 = NULL;
    char *tip, *gtip, *find, *key;
    const char *gname;
    gsize len = 0;
    uid_t uid = 0;
    gboolean kthread;
    GAppInfo *ai = NULL;
    GIcon *icon = g_generic;

    g_strlcpy(p->comm, comm, sizeof(p->comm));
    g_snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    g_file_get_contents(path, &cmd, &len, NULL);
    kthread = len == 0;
    if (!kthread) {
        /* argv[0] stops at the first NUL; Firefox rewrites its argv into one
         * space-separated string, so a path is also cut at the first space. */
        char *sp = cmd[0] == '/' ? strchr(cmd, ' ') : NULL;
        char *argv0 = sp ? g_strndup(cmd, sp - cmd) : g_strdup(cmd);
        a0 = g_path_get_basename(argv0);
        g_free(argv0);
        g_snprintf(path, sizeof(path), "/proc/%d/exe", pid);
        p->exe = g_file_read_link(path, NULL);
    }
    for (gsize i = 0; cmd && i + 1 < len; i++)
        if (cmd[i] == '\0')
            cmd[i] = ' ';

    /* comm is cut at 15 chars: prefer argv[0] basename when it extends it. */
    name = g_strdup(a0 && strlen(comm) >= 15 && g_str_has_prefix(a0, comm) ? a0 : comm);

    g_snprintf(path, sizeof(path), "/proc/%d/status", pid);
    if (g_file_get_contents(path, &status, NULL, NULL)) {
        char *u = strstr(status, "\nUid:");
        if (u)
            uid = (uid_t)strtoul(u + 5, NULL, 10);
        g_free(status);
    }
    p->uid = uid;

    if (!kthread && !(ai = app_lookup(a0)))
        ai = app_lookup(comm);
    tip = tooltip(kthread ? name : cmd);
    if (ai) {
        key = g_strdup(g_app_info_get_id(ai));
        gname = g_app_info_get_name(ai);
        if (g_app_info_get_icon(ai))
            icon = g_app_info_get_icon(ai);
        gtip = g_app_info_get_description(ai) ?
            g_markup_escape_text(g_app_info_get_description(ai), -1) : g_strdup(tip);
    } else {
        /* kworker/0:1H, kworker/u8:2... -> kworker */
        key = kthread ? g_strndup(name, strcspn(name, "/")) : g_strdup(name);
        gname = key;
        gtip = g_strdup(tip);
    }
    /* Helpers running the binary of their parent (browser content
     * processes...) belong to the parent's group. */
    parent = g_hash_table_lookup(g_rows, GINT_TO_POINTER(ppid));
    if (!ai && parent && parent->uid == uid && p->exe && parent->exe &&
        strcmp(p->exe, parent->exe) == 0)
        p->grp = parent->grp;
    else
        p->grp = group_get(key, gname, icon, uid, kthread, gtip);

    find = find_text(name, kthread ? "" : cmd);
    gtk_tree_store_insert_with_values(g_store, &p->it, &p->grp->it, -1,
        COL_PID, pid, COL_NAME, name, COL_ICON, NULL, COL_USER, user_name(uid),
        COL_CPU, 0.0, COL_MEM, (guint64)0, COL_UID, (guint)uid,
        COL_KTHREAD, kthread, COL_COUNT, 0, COL_FIND, find, COL_TIP, tip, -1);
    g_hash_table_insert(g_rows, GINT_TO_POINTER(pid), p);
    g_free(find);
    g_free(key);
    g_free(gtip);
    g_free(tip);
    g_free(name);
    g_free(a0);
    g_free(cmd);
    return p;
}

static gboolean proc_stale(gpointer key, gpointer value, gpointer data) {
    Proc *p = value;
    (void)key; (void)data;
    if (p->gen == g_gen)
        return FALSE;
    gtk_tree_store_remove(g_store, &p->it);
    return TRUE;
}

/* Push the tick sums to the group row. Crossing the 1/2 processes line
 * flips the children visibility: re-emit them so the filter re-checks. */
static gboolean group_sync(gpointer key, gpointer value, gpointer data) {
    Group *g = value;
    (void)key; (void)data;
    if (g->gen != g_gen) {
        gtk_tree_store_remove(g_store, &g->it); /* children already gone */
        return TRUE;
    }
    if (g->n != g->count || g->n_cpu != g->cpu || g->n_mem != g->mem ||
        (g->n == 1 && g->last_pid != g->pid)) {
        gboolean flip = (g->n >= 2) != (g->count >= 2);
        gtk_tree_store_set(g_store, &g->it, COL_PID, g->n == 1 ? g->last_pid : 0,
            COL_CPU, g->n_cpu, COL_MEM, g->n_mem, COL_COUNT, g->n, -1);
        g->count = g->n;
        g->cpu = g->n_cpu;
        g->mem = g->n_mem;
        g->pid = g->last_pid;
        if (flip) {
            GtkTreeModel *m = GTK_TREE_MODEL(g_store);
            GtkTreeIter c;
            if (gtk_tree_model_iter_children(m, &c, &g->it)) {
                do {
                    GtkTreePath *path = gtk_tree_model_get_path(m, &c);
                    gtk_tree_model_row_changed(m, path, &c);
                    gtk_tree_path_free(path);
                } while (gtk_tree_model_iter_next(m, &c));
            }
        }
    }
    g->n = 0;
    g->n_cpu = 0;
    g->n_mem = 0;
    return FALSE;
}

/* Rows are updated in place so the selection and the scroll survive. */
static void update_procs(guint64 dtotal) {
    DIR *d = opendir("/proc");
    struct dirent *e;
    long page = sysconf(_SC_PAGESIZE);

    if (!d)
        return;
    g_gen++;
    while ((e = readdir(d))) {
        char path[64], buf[512], comm[64];
        int pid = atoi(e->d_name);
        unsigned long ut, st, rss;
        int ppid;
        char *lp, *rp;
        int fd;
        ssize_t len;
        Proc *p;
        Group *g;
        guint64 ticks, mem;
        double cpu;

        if (pid <= 0)
            continue;
        /* One plain read() per process: stat holds times AND rss. */
        g_snprintf(path, sizeof(path), "/proc/%d/stat", pid);
        if ((fd = open(path, O_RDONLY)) < 0)
            continue;
        len = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (len <= 0)
            continue;
        buf[len] = '\0';
        lp = strchr(buf, '(');
        rp = strrchr(buf, ')');
        if (!lp || !rp || rp - lp > (int)sizeof(comm))
            continue;
        g_strlcpy(comm, lp + 1, rp - lp);
        /* ppid (4), 5..13 skipped, utime stime (14, 15), 16..23 skipped, rss (24) */
        if (sscanf(rp + 2, "%*c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu"
                   " %*d %*d %*d %*d %*d %*d %*u %*u %lu", &ppid, &ut, &st, &rss) != 4)
            continue;
        ticks = (guint64)ut + st;

        p = g_hash_table_lookup(g_rows, GINT_TO_POINTER(pid));
        if (p && strncmp(p->comm, comm, sizeof(p->comm) - 1) != 0) {
            gtk_tree_store_remove(g_store, &p->it);
            g_hash_table_remove(g_rows, GINT_TO_POINTER(pid));
            p = NULL;
        }
        if (!p) {
            p = proc_new(pid, ppid, comm);
            p->ticks = ticks; /* first sample: no CPU yet */
        }
        mem = (guint64)rss * page;
        cpu = dtotal && ticks > p->ticks ? 100.0 * (ticks - p->ticks) / dtotal : 0;
        if (cpu != p->cpu || mem != p->mem)
            gtk_tree_store_set(g_store, &p->it, COL_CPU, cpu, COL_MEM, mem, -1);
        p->cpu = cpu;
        p->mem = mem;
        p->ticks = ticks;
        p->gen = g_gen;

        g = p->grp;
        g->n++;
        g->n_cpu += cpu;
        g->n_mem += mem;
        g->last_pid = pid;
        g->gen = g_gen;
    }
    closedir(d);
    g_hash_table_foreach_remove(g_rows, proc_stale, NULL);
    g_hash_table_foreach_remove(g_groups, group_sync, NULL);
}

/* ---------- tick ---------- */

static gboolean procs_shown(void) {
    return g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(g_stack)),
                     "procs") == 0;
}

/* CPU % of a process = its ticks since the previous scan over the machine
 * ticks since then: after a hidden spell, the average over that spell. */
static void scan_procs(guint64 total) {
    update_procs(p_ptotal ? total - p_ptotal : 0);
    p_ptotal = total;
}

static gboolean tick(gpointer data) {
    guint64 total, idle, rx, tx, rd, wr;
    gint64 now = g_get_monotonic_time();
    double dt = p_time ? (now - p_time) / 1e6 : 1;
    Mem m;
    char *s, *l1, *l2;
    (void)data;

    /* Processor */
    if (read_cpu(&total, &idle)) {
        guint64 dtot = p_total ? total - p_total : 0;
        double pct = dtot ? 100.0 * (dtot - (idle - p_idle)) / dtot : 0;
        int temp = read_temp();
        double load[1] = { 0 };
        getloadavg(load, 1);
        card_push(&c_cpu, pct, 0);
        s = g_strdup_printf("%.0f %%", pct);
        gtk_label_set_text(GTK_LABEL(c_cpu.value), s);
        g_free(s);
        if (temp > 0)
            s = g_strdup_printf(_("%d cores · %d °C · load %.2f"),
                                (int)g_get_num_processors(), temp, load[0]);
        else
            s = g_strdup_printf(_("%d cores · load %.2f"),
                                (int)g_get_num_processors(), load[0]);
        gtk_label_set_text(GTK_LABEL(c_cpu.sub), s);
        g_free(s);
        /* First tick: one scan as the baseline of the first visit. */
        if (!p_ptotal || procs_shown())
            scan_procs(total);
        p_total = total;
        p_idle = idle;
    }

    /* Memory */
    read_mem(&m);
    if (m.total) {
        guint64 used = m.used;
        char *u = g_format_size_full(used, G_FORMAT_SIZE_IEC_UNITS);
        char *t = g_format_size_full(m.total, G_FORMAT_SIZE_IEC_UNITS);
        card_push(&c_mem, 100.0 * used / m.total, 0);
        s = g_strdup_printf("%.0f %%", 100.0 * used / m.total);
        gtk_label_set_text(GTK_LABEL(c_mem.value), s);
        g_free(s);
        if (m.swap_total) {
            char *sw = g_format_size_full(m.swap_total - m.swap_free,
                                          G_FORMAT_SIZE_IEC_UNITS);
            s = g_strdup_printf(_("%s of %s · swap %s"), u, t, sw);
            g_free(sw);
        } else {
            s = g_strdup_printf(_("%s of %s"), u, t);
        }
        gtk_label_set_text(GTK_LABEL(c_mem.sub), s);
        g_free(s);
        g_free(u);
        g_free(t);
    }

    /* Network and disks: rates from the previous sample. */
    read_net(&rx, &tx);
    read_disk(&rd, &wr);
    if (p_time) {
        double r = rx >= p_rx ? (rx - p_rx) / dt : 0;
        double t = tx >= p_tx ? (tx - p_tx) / dt : 0;
        double dr = rd >= p_rd ? (rd - p_rd) / dt : 0;
        double dw = wr >= p_wr ? (wr - p_wr) / dt : 0;
        char *a, *b, *m1;

        card_push(&c_net, r, t);
        s = fmt_rate(r + t);
        gtk_label_set_text(GTK_LABEL(c_net.value), s);
        g_free(s);
        a = fmt_rate(r);
        b = fmt_rate(t);
        m1 = g_strdup_printf(_("Down %s"), a);
        l1 = legend(&c_net.ca, m1);
        g_free(m1);
        m1 = g_strdup_printf(_("Up %s"), b);
        l2 = legend(&c_net.cb, m1);
        g_free(m1);
        s = g_strconcat(l1, "   ", l2, NULL);
        gtk_label_set_markup(GTK_LABEL(c_net.sub), s);
        g_free(s); g_free(l1); g_free(l2); g_free(a); g_free(b);

        card_push(&c_disk, dr, dw);
        s = fmt_rate(dr + dw);
        gtk_label_set_text(GTK_LABEL(c_disk.value), s);
        g_free(s);
        a = fmt_rate(dr);
        b = fmt_rate(dw);
        m1 = g_strdup_printf(_("Read %s"), a);
        l1 = legend(&c_disk.ca, m1);
        g_free(m1);
        m1 = g_strdup_printf(_("Write %s"), b);
        l2 = legend(&c_disk.cb, m1);
        g_free(m1);
        s = g_strconcat(l1, "   ", l2, NULL);
        gtk_label_set_markup(GTK_LABEL(c_disk.sub), s);
        g_free(s); g_free(l1); g_free(l2); g_free(a); g_free(b);
    }
    p_rx = rx; p_tx = tx; p_rd = rd; p_wr = wr;
    p_time = now;

    if (dbg()) {
        g_printerr("cocon-mon: tick %u, %u processes, %u groups, %ld us\n", g_gen,
                   g_hash_table_size(g_rows), g_hash_table_size(g_groups),
                   (long)(g_get_monotonic_time() - now));
        if (g_gen == 3) { /* grouping check: key, shown name, size */
            GHashTableIter hi;
            gpointer v;
            g_hash_table_iter_init(&hi, g_groups);
            while (g_hash_table_iter_next(&hi, NULL, &v)) {
                Group *g = v;
                char *name;
                gtk_tree_model_get(GTK_TREE_MODEL(g_store), &g->it, COL_NAME, &name, -1);
                g_printerr("cocon-mon: group %-32s %-24s %d\n", g->key, name, g->count);
                g_free(name);
            }
        }
    }
    return G_SOURCE_CONTINUE;
}

/* ---------- list view ---------- */

static gboolean find_match(GtkTreeModel *m, GtkTreeIter *it) {
    char *f;
    gboolean ok;
    gtk_tree_model_get(m, it, COL_FIND, &f, -1);
    ok = f && strstr(f, g_query);
    g_free(f);
    return ok;
}

/* Children follow their group; a group shows when it or a child matches. */
static gboolean visible_func(GtkTreeModel *m, GtkTreeIter *it, gpointer data) {
    gboolean all = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_all));
    GtkTreeIter parent, c;
    gboolean kthread;
    guint uid;
    int count;
    (void)data;

    if (gtk_tree_model_iter_parent(m, &parent, it)) {
        gtk_tree_model_get(m, &parent, COL_COUNT, &count, -1);
        return count >= 2;
    }
    gtk_tree_model_get(m, it, COL_UID, &uid, COL_KTHREAD, &kthread, -1);
    if (!all && (kthread || uid != (guint)g_uid))
        return FALSE;
    if (!g_query || !*g_query || find_match(m, it))
        return TRUE;
    if (gtk_tree_model_iter_children(m, &c, it)) {
        do {
            if (find_match(m, &c))
                return TRUE;
        } while (gtk_tree_model_iter_next(m, &c));
    }
    return FALSE;
}

static void name_cell(GtkTreeViewColumn *col, GtkCellRenderer *r, GtkTreeModel *m,
                      GtkTreeIter *it, gpointer data) {
    char *name, *s;
    int count;
    (void)col; (void)data;
    gtk_tree_model_get(m, it, COL_NAME, &name, COL_COUNT, &count, -1);
    s = count >= 2 ? g_strdup_printf("%s (%d)", name, count) : g_strdup(name);
    g_object_set(r, "text", s, NULL);
    g_free(s);
    g_free(name);
}

static void cpu_cell(GtkTreeViewColumn *col, GtkCellRenderer *r, GtkTreeModel *m,
                     GtkTreeIter *it, gpointer data) {
    double v;
    char buf[32];
    (void)col; (void)data;
    gtk_tree_model_get(m, it, COL_CPU, &v, -1);
    if (v < 0.05)
        g_strlcpy(buf, "0 %", sizeof(buf));
    else
        g_snprintf(buf, sizeof(buf), "%.1f %%", v);
    g_object_set(r, "text", buf, NULL);
}

static void mem_cell(GtkTreeViewColumn *col, GtkCellRenderer *r, GtkTreeModel *m,
                     GtkTreeIter *it, gpointer data) {
    guint64 v;
    char *s;
    (void)col; (void)data;
    gtk_tree_model_get(m, it, COL_MEM, &v, -1);
    s = v ? g_format_size_full(v, G_FORMAT_SIZE_IEC_UNITS) : g_strdup("");
    g_object_set(r, "text", s, NULL);
    g_free(s);
}

static void pid_cell(GtkTreeViewColumn *col, GtkCellRenderer *r, GtkTreeModel *m,
                     GtkTreeIter *it, gpointer data) {
    int v;
    char buf[16] = "";
    (void)col; (void)data;
    gtk_tree_model_get(m, it, COL_PID, &v, -1);
    if (v > 0)
        g_snprintf(buf, sizeof(buf), "%d", v);
    g_object_set(r, "text", buf, NULL);
}

static void add_column(const char *title, int col, GtkTreeCellDataFunc fn,
                       float xalign) {
    GtkCellRenderer *r = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *c;
    g_object_set(r, "xalign", xalign, NULL);
    if (fn) {
        c = gtk_tree_view_column_new_with_attributes(title, r, NULL);
        gtk_tree_view_column_set_cell_data_func(c, r, fn, NULL, NULL);
    } else {
        c = gtk_tree_view_column_new_with_attributes(title, r, "text", col, NULL);
    }
    gtk_tree_view_column_set_min_width(c, 90);
    gtk_tree_view_column_set_alignment(c, xalign);
    gtk_tree_view_column_set_sort_column_id(c, col);
    gtk_tree_view_column_set_resizable(c, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(g_view), c);
}

/* First column: icon + name, carries the expanders. */
static void add_name_column(void) {
    GtkTreeViewColumn *c = gtk_tree_view_column_new();
    GtkCellRenderer *ri = gtk_cell_renderer_pixbuf_new();
    GtkCellRenderer *rt = gtk_cell_renderer_text_new();
    g_object_set(ri, "stock-size", GTK_ICON_SIZE_LARGE_TOOLBAR, NULL);
    g_object_set(rt, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    gtk_tree_view_column_set_title(c, _("Name"));
    gtk_tree_view_column_pack_start(c, ri, FALSE);
    gtk_tree_view_column_add_attribute(c, ri, "gicon", COL_ICON);
    gtk_tree_view_column_pack_start(c, rt, TRUE);
    gtk_tree_view_column_set_cell_data_func(c, rt, name_cell, NULL, NULL);
    gtk_tree_view_column_set_expand(c, TRUE);
    gtk_tree_view_column_set_sort_column_id(c, COL_NAME);
    gtk_tree_view_column_set_resizable(c, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(g_view), c);
}

static void refilter(void) {
    gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(g_filter));
}

static void on_search(GtkSearchEntry *e, gpointer data) {
    (void)data;
    g_free(g_query);
    g_query = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(e)), -1);
    refilter();
}

static void on_all(GtkToggleButton *b, gpointer data) {
    (void)b; (void)data;
    refilter();
}

static void on_selection(GtkTreeSelection *sel, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(g_end, gtk_tree_selection_count_selected_rows(sel) > 0);
}

/* Selected row -> its pids (a whole group, or one process) and name. */
static GArray *selected_pids(char **name) {
    GtkTreeModel *m;
    GtkTreeIter it, fit, sit, c;
    GArray *pids = g_array_new(FALSE, FALSE, sizeof(int));
    int pid, count;

    if (!gtk_tree_selection_get_selected(
            gtk_tree_view_get_selection(GTK_TREE_VIEW(g_view)), &m, &it))
        return pids;
    gtk_tree_model_sort_convert_iter_to_child_iter(GTK_TREE_MODEL_SORT(g_sort), &fit, &it);
    gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(g_filter),
                                                     &sit, &fit);
    m = GTK_TREE_MODEL(g_store);
    gtk_tree_model_get(m, &sit, COL_PID, &pid, COL_NAME, name, COL_COUNT, &count, -1);
    if (count >= 2 && gtk_tree_model_iter_children(m, &c, &sit)) {
        do {
            gtk_tree_model_get(m, &c, COL_PID, &pid, -1);
            if (pid > 0)
                g_array_append_val(pids, pid);
        } while (gtk_tree_model_iter_next(m, &c));
    } else if (pid > 0) { /* never kill(0): our own process group */
        g_array_append_val(pids, pid);
    }
    return pids;
}

static void end_process(void) {
    char *name = NULL;
    GArray *pids = selected_pids(&name);
    GtkWidget *dlg;
    int res, err = 0;

    if (pids->len == 0)
        goto out;
    dlg = gtk_message_dialog_new(GTK_WINDOW(g_win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, _("End “%s”?"), name);
    if (pids->len > 1)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
            ngettext("%u process will be stopped. Unsaved data will be lost.",
                     "%u processes will be stopped. Unsaved data will be lost.",
                     pids->len), pids->len);
    else
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s",
            _("Unsaved data in this program will be lost."));
    gtk_dialog_add_buttons(GTK_DIALOG(dlg), _("_Cancel"), GTK_RESPONSE_CANCEL,
                           _("_End Process"), GTK_RESPONSE_ACCEPT, NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(
        gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT)),
        "destructive-action");
    res = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (res != GTK_RESPONSE_ACCEPT)
        goto out;

    for (guint i = 0; i < pids->len; i++)
        if (kill(g_array_index(pids, int, i), SIGTERM) != 0 && errno != ESRCH)
            err = errno;
    if (err) {
        dlg = gtk_message_dialog_new(GTK_WINDOW(g_win), GTK_DIALOG_MODAL,
            GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, _("Could not end “%s”"), name);
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s",
            err == EPERM ? _("This process belongs to another user.")
                         : g_strerror(err));
        gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
    }
out:
    g_array_free(pids, TRUE);
    g_free(name);
}

/* ---------- pages ---------- */

static void show_procs(gboolean search) {
    guint64 total, idle;
    if (!procs_shown() && read_cpu(&total, &idle))
        scan_procs(total); /* fresh at once, not one second late */
    gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "procs");
    gtk_widget_grab_focus(search ? g_search : g_view);
}

static void show_overview(void) {
    gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "overview");
}

static void on_procs(GtkButton *b, gpointer data) {
    (void)b; (void)data;
    show_procs(FALSE);
}

static void on_back(GtkButton *b, gpointer data) {
    (void)b; (void)data;
    show_overview();
}

static void on_end(GtkButton *b, gpointer data) {
    (void)b; (void)data;
    end_process();
}

static gboolean on_view_key(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    (void)w; (void)data;
    if (ev->keyval == GDK_KEY_Delete) {
        end_process();
        return TRUE;
    }
    return FALSE;
}

static gboolean on_win_key(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    gboolean ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    (void)w; (void)data;
    if (ev->keyval == GDK_KEY_f && ctrl) {
        show_procs(TRUE);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_q && ctrl) {
        gtk_widget_destroy(g_win);
        return TRUE;
    }
    if (!procs_shown())
        return FALSE;
    /* Escape clears the search first, then goes back. */
    if (ev->keyval == GDK_KEY_Escape ||
        (ev->keyval == GDK_KEY_Left && (ev->state & GDK_MOD1_MASK))) {
        if (ev->keyval == GDK_KEY_Escape && *gtk_entry_get_text(GTK_ENTRY(g_search)))
            gtk_entry_set_text(GTK_ENTRY(g_search), "");
        else
            show_overview();
        return TRUE;
    }
    /* Typing in the list goes to the search (printable keys only: Delete
     * must still reach the list). */
    if (!gtk_widget_has_focus(g_search) &&
        !(ev->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) &&
        g_unichar_isgraph(gdk_keyval_to_unicode(ev->keyval)) &&
        gtk_search_entry_handle_event(GTK_SEARCH_ENTRY(g_search), (GdkEvent *)ev)) {
        gtk_widget_grab_focus(g_search);
        gtk_editable_set_position(GTK_EDITABLE(g_search), -1);
        return TRUE;
    }
    return FALSE;
}

/* ---------- window ---------- */

static GtkWidget *icon_label_button(const char *label, const char *icon,
                                    GtkPositionType pos) {
    GtkWidget *b = gtk_button_new_with_mnemonic(label);
    gtk_button_set_image(GTK_BUTTON(b),
        gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON));
    gtk_button_set_image_position(GTK_BUTTON(b), pos);
    gtk_button_set_always_show_image(GTK_BUTTON(b), TRUE);
    return b;
}

/* Page 1: the four cards, 2x2, sharing the whole window. */
static GtkWidget *overview_page(void) {
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *grid = gtk_grid_new(), *bar, *b;

    /* Palette: one hue per card, two for the in/out pairs. */
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
    gtk_widget_set_vexpand(grid, TRUE);
    gtk_grid_attach(GTK_GRID(grid),
        card_new(&c_cpu, _("Processor"), "#3b82f6", NULL, 100, 0), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
        card_new(&c_mem, _("Memory"), "#a855f7", NULL, 100, 0), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
        card_new(&c_net, _("Network"), "#22c55e", "#f59e0b", 0, 10e3), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid),
        card_new(&c_disk, _("Disks"), "#06b6d4", "#ef4444", 0, 100e3), 1, 1, 1, 1);
    gtk_box_pack_start(GTK_BOX(vbox), grid, TRUE, TRUE, 0);

    bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    b = icon_label_button(_("_Processes"), "go-next-symbolic", GTK_POS_RIGHT);
    gtk_widget_set_tooltip_text(b, _("Running applications and processes"));
    g_signal_connect(b, "clicked", G_CALLBACK(on_procs), NULL);
    gtk_box_pack_end(GTK_BOX(bar), b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);
    return vbox;
}

/* Page 2: back, search, filters and the process tree. */
static GtkWidget *procs_page(void) {
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *back, *scroll;

    back = icon_label_button(_("_Back"), "go-previous-symbolic", GTK_POS_LEFT);
    gtk_widget_set_tooltip_text(back, _("Back to the graphs (Esc)"));
    g_signal_connect(back, "clicked", G_CALLBACK(on_back), NULL);
    g_search = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_search), _("Search an application or a process"));
    g_signal_connect(g_search, "search-changed", G_CALLBACK(on_search), NULL);
    g_all = gtk_check_button_new_with_mnemonic(_("_All processes"));
    g_signal_connect(g_all, "toggled", G_CALLBACK(on_all), NULL);
    g_end = gtk_button_new_with_mnemonic(_("_End Process"));
    gtk_widget_set_sensitive(g_end, FALSE);
    g_signal_connect(g_end, "clicked", G_CALLBACK(on_end), NULL);
    gtk_box_pack_start(GTK_BOX(bar), back, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), g_search, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bar), g_all, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar), g_end, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);

    g_store = gtk_tree_store_new(N_COLS, G_TYPE_INT, G_TYPE_STRING, G_TYPE_ICON,
        G_TYPE_STRING, G_TYPE_DOUBLE, G_TYPE_UINT64, G_TYPE_UINT, G_TYPE_BOOLEAN,
        G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING);
    g_filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(g_store), NULL);
    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(g_filter),
                                           visible_func, NULL, NULL);
    g_sort = gtk_tree_model_sort_new_with_model(g_filter);
    gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(g_sort), COL_CPU,
                                         GTK_SORT_DESCENDING);

    g_view = gtk_tree_view_new_with_model(g_sort);
    gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(g_view), COL_TIP);
    gtk_tree_view_set_enable_search(GTK_TREE_VIEW(g_view), FALSE);
    add_name_column();
    add_column(_("User"), COL_USER, NULL, 0);
    add_column(_("CPU"), COL_CPU, cpu_cell, 1);
    add_column(_("Memory"), COL_MEM, mem_cell, 1);
    add_column(_("ID"), COL_PID, pid_cell, 1);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(g_view)), "changed",
                     G_CALLBACK(on_selection), NULL);
    g_signal_connect(g_view, "key-press-event", G_CALLBACK(on_view_key), NULL);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroll), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(scroll), g_view);
    gtk_box_pack_start(GTK_BOX(vbox), scroll, TRUE, TRUE, 0);
    return vbox;
}

static void build_window(GtkApplication *app) {
    GtkCssProvider *css = gtk_css_provider_new();

    g_win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(g_win), _("System Monitor"));
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "cocon-mon");
    gtk_window_set_default_size(GTK_WINDOW(g_win), 860, 600);
    gtk_widget_set_name(g_win, "cocon-mon");

    /* theme_fg_color: every GTK 3 theme has it, fg_color is not in all */
    gtk_css_provider_load_from_data(css,
        "#cocon-mon .card { background: alpha(@theme_fg_color, 0.05); "
        "border: 1px solid alpha(@theme_fg_color, 0.08); border-radius: 10px; "
        "padding: 12px 14px; }"
        "#cocon-mon .card-title { color: @theme_fg_color; font-weight: bold; }"
        "#cocon-mon .card-value { color: @theme_fg_color; font-size: 20px; font-weight: bold; }"
        "#cocon-mon .card-sub { color: alpha(@theme_fg_color, 0.6); font-size: 12px; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    g_stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(g_stack),
                                  GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    gtk_stack_set_transition_duration(GTK_STACK(g_stack), 150);
    gtk_container_set_border_width(GTK_CONTAINER(g_stack), 12);
    gtk_stack_add_named(GTK_STACK(g_stack), overview_page(), "overview");
    gtk_stack_add_named(GTK_STACK(g_stack), procs_page(), "procs");
    gtk_container_add(GTK_CONTAINER(g_win), g_stack);
    g_signal_connect(g_win, "key-press-event", G_CALLBACK(on_win_key), NULL);

    gtk_widget_show_all(g_win);
    tick(NULL);
    g_timeout_add(TICK_MS, tick, NULL);
}

static void on_activate(GtkApplication *app, gpointer data) {
    (void)data;
    if (g_win)
        gtk_window_present(GTK_WINDOW(g_win));
    else
        build_window(app);
}

int main(int argc, char **argv) {
    int st;

    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);

    g_uid = getuid();
    g_rows = g_hash_table_new_full(NULL, NULL, NULL, proc_free);
    g_users = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    g_groups = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, group_free);
    g_generic = g_themed_icon_new_with_default_fallbacks("application-x-executable");
    load_apps();
    find_temp();

    g_app = gtk_application_new(APP_ID, G_APPLICATION_FLAGS_NONE);
    g_signal_connect(g_app, "activate", G_CALLBACK(on_activate), NULL);
    st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    return st;
}
