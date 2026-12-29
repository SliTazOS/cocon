/* cocon-ctrl — GNOME-style quick-settings dropdown for SliTaz + LXDE/Openbox.
 *
 * - Small top-right panel: Wi-Fi, Bluetooth, dark mode, sound, brightness,
 *   stats, Packages/System launchers, session.
 * - Single-instance via GtkApplication: `cocon-ctrl --toggle` shows/hides it.
 * - `cocon-ctrl --daemon`: stays in background and watches the key stream
 *   with XRecord (no grab); a lone Ctrl+Super press toggles the panel.
 * - Optional lxpanel launchbar button (stuff/cocon-ctrl-panel-setup).
 * - Backends are stock SliTaz commands (wpa/ifconfig, pactl, cocon-logout…),
 *   run async so the UI never blocks; privileged bits go through
 *   `cocon-su cocon-ctrl-helper` (doas: no password for admins), else
 *   `tazbox su` (no sudo on the ISOs).
 *
 * Build: see src/Makefile. Runtime deps: gtk+3, glib, X11 (already on SliTaz).
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: OpenCode
 * Reviewer: Claude (Anthropic)
 */
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/Xproto.h>
#include <X11/extensions/record.h>
#include <pthread.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-ctrl"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

#define APP_ID "org.slitaz.cocon.ctrl"

/* Overridable for tests (fake sysfs/proc tree) */
#ifndef SYS_NET
#define SYS_NET "/sys/class/net"
#endif
#ifndef SYS_BT
#define SYS_BT "/sys/class/bluetooth"
#endif
#ifndef SYS_USB
#define SYS_USB "/sys/bus/usb/devices"
#endif
#ifndef SYS_BL
#define SYS_BL "/sys/class/backlight"
#endif
#ifndef PROC_MEMINFO
#define PROC_MEMINFO "/proc/meminfo"
#endif
#ifndef PROC_ROUTE
#define PROC_ROUTE "/proc/net/route"
#endif
#ifndef CTRL_HELPER
#define CTRL_HELPER "/usr/libexec/cocon-ctrl-helper"
#endif
#define THEME_DARK "SliTaz-Dark"
#define THEME_LIGHT "SliTaz-Light"
#define ICONS_DARK "SliTaz-Dark-Icons"
#define ICONS_LIGHT "SliTaz-Light-Icons"
#define PANEL_W 384
#define POLL_S 2                /* stats refresh interval */
#define VOL_DEBOUNCE_MS 400

static GtkApplication *g_app;
static GtkWidget *g_win;
static GtkWidget *g_sw_wifi, *g_sw_dark, *g_sw_bt;
static GtkWidget *g_wifi_sub, *g_bt_sub, *g_vol_label;
static GtkWidget *g_dark_img, *g_dark_sub;
static GtkWidget *g_bt_dev_btn;
static GtkWidget *g_wifi_row, *g_bt_row;
static GtkWidget *g_bl_row, *g_bl_scale, *g_bl_label;
static GtkWidget *g_mute_btn, *g_vol_scale;
static GtkWidget *g_ctl_combo;  /* ALSA control selector, see snd_ctl_sync() */
static GtkWidget *g_st_bat, *g_st_net, *g_st_mem;
static GtkWidget *g_box_bat;
static gboolean g_daemon = FALSE;
static gboolean g_syncing = FALSE;      /* programmatic widget updates */
static int g_pending_vol = -1;
static guint g_vol_timer = 0;
static int g_pending_bl = -1;
static guint g_bl_timer = 0;
static volatile gboolean g_combo_armed = FALSE;
static volatile gboolean g_other_key = FALSE;
static gint64 g_bt_settle_until = 0; /* skip BT resync right after a toggle */
static gint g_bt_want = -1;          /* wanted BT state while settling */

static gboolean dbg(void) {
    return getenv("COCON_CTRL_DEBUG") != NULL;
}

#define DBG(...) do { \
    if (dbg()) { g_printerr("cocon-ctrl-hk: " __VA_ARGS__); } \
} while (0)

static void refresh_stats(void);
static gboolean on_poll(gpointer u);

/* ---------- small helpers ---------- */

/* Run argv, capture stdout (caller frees). NULL on error. */
static char *run_capture(const char *argv[]) {
    char *out = NULL;
    int st = 0;
    GError *err = NULL;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
            NULL, NULL, &out, NULL, &st, &err)) {
        g_clear_error(&err);
        return NULL;
    }
    if (st != 0) {
        g_free(out);
        return NULL;
    }
    return out;
}

/* Fire and forget a command line. NOTE: parsed by g_shell_parse_argv, not
 * by a shell: no redirections or "||" here (they would become arguments),
 * wrap in `sh -c '...'` when shell syntax is needed. */
static void run_async(const char *cmdline) {
    GError *err = NULL;
    if (!g_spawn_command_line_async(cmdline, &err)) {
        g_warning("cocon-ctrl: spawn failed '%s': %s", cmdline,
            err ? err->message : "?");
        g_clear_error(&err);
    }
}

/* First line of a sysfs/proc file, stripped. Caller frees, NULL if unreadable. */
static char *read_first_line(const char *path) {
    char *c = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &c, &len, NULL) || !c)
        return NULL;
    g_strstrip(c);
    return c;
}

static char *home_path(const char *rel) {
    return g_build_filename(g_get_home_dir(), rel, NULL);
}

/* Replace every occurrence of `from` with `to` inside file `path`. No-op if
 * the file is missing or `from` is absent. */
static void file_replace(const char *path, const char *from, const char *to) {
    char *c = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &c, &len, NULL) || !c)
        return;
    if (!strstr(c, from)) {
        g_free(c);
        return;
    }
    GString *gs = g_string_new(NULL);
    const char *p = c;
    size_t fl = strlen(from);
    while (*p) {
        const char *hit = strstr(p, from);
        if (!hit) {
            g_string_append(gs, p);
            break;
        }
        g_string_append_len(gs, p, hit - p);
        g_string_append(gs, to);
        p = hit + fl;
    }
    g_file_set_contents(path, gs->str, -1, NULL);
    g_string_free(gs, TRUE);
    g_free(c);
}

/* Set KEY=VAL in a shell/ini-style file: replace the line if the key exists,
 * else append. Creates the file (with [Settings] header for settings.ini). */
static void file_ensure_key(const char *path, const char *key, const char *val,
        gboolean ini_header) {
    char *c = NULL;
    gsize len = 0;
    char *line = g_strdup_printf("%s=%s\n", key, val);
    if (!g_file_get_contents(path, &c, &len, NULL) || !c) {
        GString *gs = g_string_new(NULL);
        if (ini_header)
            g_string_append(gs, "[Settings]\n");
        g_string_append(gs, line);
        g_file_set_contents(path, gs->str, -1, NULL);
        g_string_free(gs, TRUE);
        g_free(line);
        return;
    }
    GString *gs = g_string_new(NULL);
    gboolean found = FALSE;
    size_t kl = strlen(key);
    char **lines = g_strsplit(c, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        if (!lines[i][0] && !lines[i + 1])
            continue; /* trailing empty from final newline: no extra blank */
        if (!strncmp(lines[i], key, kl) && lines[i][kl] == '=') {
            g_string_append(gs, key);
            g_string_append_c(gs, '=');
            g_string_append(gs, val);
            g_string_append_c(gs, '\n');
            found = TRUE;
        } else {
            g_string_append(gs, lines[i]);
            g_string_append_c(gs, '\n');
        }
    }
    if (!found)
        g_string_append(gs, line);
    g_file_set_contents(path, gs->str, -1, NULL);
    g_strfreev(lines);
    g_string_free(gs, TRUE);
    g_free(c);
    g_free(line);
}

/* ---------- Wi-Fi backend (stock SliTaz: ifconfig + /etc/init.d/network.sh) ---------- */

/* Is net interface `name` wireless? (cfg80211 exposes phy80211, old wext
 * drivers a wireless/ dir) */
static gboolean net_is_wireless(const char *name) {
    char *p = g_build_filename(SYS_NET, name, "phy80211", NULL);
    char *q = g_build_filename(SYS_NET, name, "wireless", NULL);
    gboolean w = g_file_test(p, G_FILE_TEST_EXISTS)
        || g_file_test(q, G_FILE_TEST_EXISTS);
    g_free(p);
    g_free(q);
    return w;
}

/* First wireless interface into buf, FALSE if there is no Wi-Fi hardware. */
static gboolean wifi_iface(char *buf, size_t len) {
    DIR *d = opendir(SYS_NET);
    if (!d)
        return FALSE;
    gboolean found = FALSE;
    struct dirent *e;
    while (!found && (e = readdir(d)))
        if (e->d_name[0] != '.' && net_is_wireless(e->d_name)) {
            g_strlcpy(buf, e->d_name, len);
            found = TRUE;
        }
    closedir(d);
    return found;
}

/* Interface holding the default route (the one really used), FALSE if
 * offline. /proc/net/route: "Iface Destination ..." hex, 00000000 = default */
static gboolean net_default_iface(char *buf, size_t len) {
    char *c = NULL;
    if (!g_file_get_contents(PROC_ROUTE, &c, NULL, NULL) || !c)
        return FALSE;
    gboolean found = FALSE;
    char **lines = g_strsplit(c, "\n", -1);
    /* The file is empty (no header line either) until a route table
     * exists, e.g. lo down: lines[0] is then the terminating NULL. */
    for (int i = 1; lines[0] && lines[i] && !found; i++) {
        char ifn[32], dst[16];
        if (sscanf(lines[i], "%31s %15s", ifn, dst) == 2
                && !strcmp(dst, "00000000")) {
            g_strlcpy(buf, ifn, len);
            found = TRUE;
        }
    }
    g_strfreev(lines);
    g_free(c);
    return found;
}

/* IPv4 address of interface `name` into buf, FALSE if it has none. */
static gboolean net_ipv4(const char *name, char *buf, size_t len) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return FALSE;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    g_strlcpy(ifr.ifr_name, name, IFNAMSIZ);
    gboolean ok = ioctl(fd, SIOCGIFADDR, &ifr) == 0;
    close(fd);
    if (ok)
        g_strlcpy(buf,
            inet_ntoa(((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr), len);
    return ok;
}

/* ---------- Memory (/proc/meminfo, used = total - available) ---------- */

/* RAM used/total in kB, FALSE if unreadable. */
static gboolean mem_info(long *used, long *total) {
    char *c = NULL;
    if (!g_file_get_contents(PROC_MEMINFO, &c, NULL, NULL) || !c)
        return FALSE;
    long tot = -1, avail = -1;
    const char *p = strstr(c, "MemTotal:");
    if (p)
        tot = atol(p + 9);
    p = strstr(c, "MemAvailable:");
    if (p)
        avail = atol(p + 13);
    g_free(c);
    if (tot <= 0 || avail < 0)
        return FALSE;
    *used = tot - avail;
    *total = tot;
    return TRUE;
}

typedef struct {
    gboolean present;           /* Wi-Fi hardware exists */
    char iface[32];
    gboolean up;
    char essid[64];
    int qual, qual_max;         /* -1 if unknown */
} WifiInfo;

static WifiInfo wifi_info(void) {
    WifiInfo w;
    memset(&w, 0, sizeof w);
    w.qual = w.qual_max = -1;
    w.present = wifi_iface(w.iface, sizeof w.iface);
    if (!w.present)
        return w;
    char *opp = g_build_filename(SYS_NET, w.iface, "operstate", NULL);
    char *op = read_first_line(opp);
    g_free(opp);
    w.up = op && !strcmp(op, "up");
    g_free(op);
    const char *argv[] = { "iwconfig", w.iface, NULL };
    char *out = run_capture(argv);
    if (!out)
        return w;
    /* ESSID:"name" (elsewhere: off/any = not associated) */
    const char *e = strstr(out, "ESSID:\"");
    if (e) {
        e += 7;
        size_t i = 0;
        while (*e && *e != '"' && i < sizeof(w.essid) - 1)
            w.essid[i++] = *e++;
        w.essid[i] = 0;
        if (!strcmp(w.essid, "off") || !strcmp(w.essid, "any"))
            w.essid[0] = 0;
    }
    /* Link Quality=56/70 (older tools: Quality:56/70) */
    const char *q = strstr(out, "Quality=");
    if (!q)
        q = strstr(out, "Quality:");
    if (q) {
        q = strchr(q, '=') ? strchr(q, '=') + 1 : strchr(q, ':') + 1;
        if (q)
            sscanf(q, "%d/%d", &w.qual, &w.qual_max);
    }
    g_free(out);
    return w;
}

/* Root launcher for the helper: cocon-su (doas nopass rule for admins,
 * root password otherwise), tazbox su when cocon-su is not installed. */
static const char *su_cmd(void) {
    static const char *su;
    if (!su) {
        char *p = g_find_program_in_path("cocon-su");
        su = p ? "cocon-su" : "tazbox su";
        g_free(p);
    }
    return su;
}

/* No network chosen yet: network.conf still holds the WIFI_ESSID="any"
 * placeholder (or none), network.sh would start and associate with
 * nothing. */
static gboolean wifi_no_network(void) {
    char *c = NULL;
    if (!g_file_get_contents("/etc/network.conf", &c, NULL, NULL) || !c)
        return FALSE;
    gboolean none = TRUE;
    char **lines = g_strsplit(c, "\n", -1);
    for (int i = 0; lines[i]; i++)
        if (g_str_has_prefix(lines[i], "WIFI_ESSID=")) {
            char *v = g_strstrip(g_strdelimit(
                g_strdup(lines[i] + 11), "\"'", ' '));
            none = !*v || !strcmp(v, "any");
            g_free(v);
        }
    g_strfreev(lines);
    g_free(c);
    return none;
}

static void wifi_set(gboolean on) {
    char ifn[32];
    if (!wifi_iface(ifn, sizeof ifn))
        return;
    /* root half in the helper: tazbox su only passes plain words */
    char *cmd = g_strdup_printf("%s " CTRL_HELPER " wifi %s %s", su_cmd(),
        on ? "on" : "off", ifn);
    run_async(cmd);
    g_free(cmd);
}

/* ---------- Bluetooth (trame backend, tested Sep 2026) ----------
 *
 * Full control goes through `trame bluetooth` (power on/off/status,
 * on-demand bluetoothd, rfkill handling, bluetoothctl timeout guards).
 * Without trame the row is display-only from the kernel rfkill state.
 * The row shows as soon as the chip exists, even with its driver kept
 * out at boot (modprobe.blacklist=btusb): trame power on loads it.
 * Status queries run `bluetoothctl show` under $BT_TIMEOUT (set to 2 s
 * in main() so the 2 s GUI poll can never block long on a hung daemon). */

static gboolean bt_adapter(void) {
    DIR *d = opendir(SYS_BT);
    if (!d)
        return FALSE;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            n++;
    closedir(d);
    return n > 0;
}

/* A USB bluetooth chip (interface class e0/01/01), driver loaded or not. */
static gboolean bt_chip(void) {
    DIR *d = opendir(SYS_USB);
    if (!d)
        return FALSE;
    gboolean found = FALSE;
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        const char *attr[] = { "bInterfaceClass", "bInterfaceSubClass",
            "bInterfaceProtocol" };
        const char *want[] = { "e0", "01", "01" };
        gboolean ok = TRUE;
        for (int i = 0; ok && i < 3; i++) {
            char *p = g_build_filename(SYS_USB, e->d_name, attr[i], NULL);
            char *v = read_first_line(p);
            ok = v && !strcmp(v, want[i]);
            g_free(p);
            g_free(v);
        }
        found = ok;
    }
    closedir(d);
    return found;
}

static gboolean bt_trame(void) {
    char *p = g_find_program_in_path("trame");
    gboolean found = (p != NULL);
    g_free(p);
    return found;
}

/* Any bluetooth rfkill entry hard- or soft-blocked? (kernel side only) */
static gboolean bt_rfkill_blocked(void) {
    DIR *d = opendir("/sys/class/rfkill");
    if (!d)
        return FALSE;
    gboolean blocked = FALSE;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char *base = g_build_filename("/sys/class/rfkill", e->d_name, NULL);
        char *type = g_build_filename(base, "type", NULL);
        char *t = read_first_line(type);
        g_free(type);
        if (!t || strcmp(t, "bluetooth")) {
            g_free(t);
            g_free(base);
            continue;
        }
        g_free(t);
        char *hp = g_build_filename(base, "hard", NULL);
        char *sp = g_build_filename(base, "soft", NULL);
        char *h = read_first_line(hp);
        char *s = read_first_line(sp);
        g_free(hp);
        g_free(sp);
        if ((h && !strcmp(h, "1")) || (s && !strcmp(s, "1")))
            blocked = TRUE;
        g_free(h);
        g_free(s);
        g_free(base);
        if (blocked)
            break;
    }
    closedir(d);
    return blocked;
}

typedef struct {
    gboolean usable;              /* trame + adapter: switch enabled */
    gboolean present;             /* kernel adapter exists */
    gboolean on;
    char addr[32];
} BtInfo;

static BtInfo bt_info(void) {
    BtInfo b;
    memset(&b, 0, sizeof b);
    gboolean adapter = bt_adapter();
    b.present = adapter || bt_chip();
    if (!b.present)
        return b;
    if (!bt_trame()) {
        if (!adapter)
            return b; /* no driver: off, nothing to switch without trame */
        b.on = !bt_rfkill_blocked(); /* kernel side only, display-only */
        return b;
    }
    b.usable = TRUE;
    const char *argv[] = {
        "sh", "-c", "BT_TIMEOUT=2 trame bluetooth status --json", NULL };
    char *out = run_capture(argv);
    if (!out)
        return b;
    b.on = !!strstr(out, "\"powered\":true");
    const char *a = strstr(out, "\"address\":\"");
    if (a) {
        a += 11;
        size_t i = 0;
        while (*a && *a != '"' && i < sizeof(b.addr) - 1)
            b.addr[i++] = *a++;
        b.addr[i] = 0;
    }
    g_free(out);
    return b;
}

static void bt_set(gboolean on) {
    /* trame_require_root inside: root via the helper, like wifi_set */
    char *cmd = g_strdup_printf("%s " CTRL_HELPER " bt %s", su_cmd(),
        on ? "on" : "off");
    run_async(cmd);
    g_free(cmd);
}

/* ---------- Sound backend (pactl, amixer when no PulseAudio) ----------
 * core flavors ship ALSA only (alsa-utils, no pulseaudio): without the
 * amixer fallback the row showed no value and a slider that did nothing. */

typedef struct {
    gboolean ok;                /* FALSE = no sound device */
    char sink[128];
    int vol;                    /* -1 if unknown */
    gboolean mute;
} SndInfo;

static gboolean g_snd_alsa;     /* backend picked by the last snd_info() */
static int g_alsa_card = -1;    /* card found by snd_info_alsa(), -1 = default */
/* ALSA control the slider drives: the user's pick (ctrl.conf, sound
 * selector) or Master, then PCM. Some AC97 cards (ICH4) have a Master
 * that changes nothing: only PCM sets the level, bug #1060. */
static char g_alsa_pref[64];    /* from ctrl.conf, "" = automatic */
static char g_alsa_ctl[64] = "Master";

#define CTRL_CONF ".config/cocon/ctrl.conf"

static void snd_conf_load(void) {
    char *path = home_path(CTRL_CONF);
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        char *c = g_key_file_get_string(kf, "sound", "control", NULL);
        if (c) {
            g_strlcpy(g_alsa_pref, g_strstrip(c), sizeof g_alsa_pref);
            g_free(c);
        }
    }
    g_key_file_free(kf);
    g_free(path);
}

static void snd_conf_save(void) {
    char *path = home_path(CTRL_CONF);
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_string(kf, "sound", "control", g_alsa_pref);
    g_key_file_save_to_file(kf, path, NULL);
    g_key_file_free(kf);
    g_free(dir);
    g_free(path);
}

/* One control via amixer: last line holds "[63%] ... [on]" */
static SndInfo snd_info_card(int card, const char *ctl) {
    SndInfo s;
    memset(&s, 0, sizeof s);
    s.vol = -1;
    char num[16];
    g_snprintf(num, sizeof num, "%d", card);
    const char *def_argv[] = { "amixer", "sget", ctl, NULL };
    const char *card_argv[] = { "amixer", "-c", num, "sget", ctl, NULL };
    char *out = run_capture(card < 0 ? def_argv : card_argv);
    if (!out)
        return s;
    char *line = strrchr(g_strchomp(out), '\n');
    line = line ? line + 1 : out;
    const char *pct = strchr(line, '%');
    if (pct) {
        const char *p = pct;
        while (p > line && *(p - 1) >= '0' && *(p - 1) <= '9')
            p--;
        s.vol = atoi(p);
        s.mute = strstr(line, "[off]") != NULL;
        g_strlcpy(s.sink, ctl, sizeof s.sink);
        s.ok = TRUE;
    }
    g_free(out);
    return s;
}

/* ctl on the last card that answered, then on every card: on many
 * laptops card 0 is the HDMI output of the GPU, the speakers are card 1. */
static SndInfo snd_info_ctl(const char *ctl) {
    SndInfo s = snd_info_card(g_alsa_card, ctl);
    if (s.ok)
        return s;
    for (int card = 0; card < 8; card++) {
        char *dir = g_strdup_printf("/proc/asound/card%d", card);
        gboolean present = g_file_test(dir, G_FILE_TEST_IS_DIR);
        g_free(dir);
        if (!present)
            continue;
        s = snd_info_card(card, ctl);
        if (s.ok) {
            g_alsa_card = card;
            return s;
        }
    }
    return s;
}

/* The user's control first, then Master, then PCM (cards without Master) */
static SndInfo snd_info_alsa(void) {
    const char *try[] = { g_alsa_pref, "Master", "PCM" };
    SndInfo s;
    memset(&s, 0, sizeof s);
    s.vol = -1;
    for (size_t i = 0; i < G_N_ELEMENTS(try); i++) {
        if (!try[i][0])
            continue;
        s = snd_info_ctl(try[i]);
        if (s.ok) {
            g_strlcpy(g_alsa_ctl, try[i], sizeof g_alsa_ctl);
            return s;
        }
    }
    return s;
}

/* Playback controls with a volume on the card in use, one per line in the
 * returned array ("Master", "PCM", "Headphone"...). NULL on error. */
static char **snd_alsa_controls(void) {
    char num[16];
    g_snprintf(num, sizeof num, "%d", g_alsa_card);
    const char *def_argv[] = { "amixer", "scontents", NULL };
    const char *card_argv[] = { "amixer", "-c", num, "scontents", NULL };
    char *out = run_capture(g_alsa_card < 0 ? def_argv : card_argv);
    if (!out)
        return NULL;
    GPtrArray *a = g_ptr_array_new();
    char *name = NULL;
    char **lines = g_strsplit(out, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        /* Simple mixer control 'Master',0 */
        if (!strncmp(lines[i], "Simple mixer control '", 22)) {
            g_free(name);
            name = NULL;
            const char *b = lines[i] + 22;
            const char *e = strrchr(b, '\'');
            /* index 0 only: "Name,1" controls are rare duplicates */
            if (e && !strcmp(e, "',0"))
                name = g_strndup(b, e - b);
        } else if (name && strstr(lines[i], "Capabilities:")) {
            /* Outputs have a volume and a mute switch: that leaves out
             * codec effects (AC97 "3D Control") and SOF DSP gains
             * ("PGA1.0 1 Master"). Master and PCM are always kept. */
            gboolean out = strstr(lines[i], " pvolume")
                && (strstr(lines[i], " pswitch")
                    || !strcmp(name, "Master") || !strcmp(name, "PCM"));
            if (out)
                g_ptr_array_add(a, name);
            else
                g_free(name);
            name = NULL;
        }
    }
    g_free(name);
    g_strfreev(lines);
    g_free(out);
    g_ptr_array_add(a, NULL);
    return (char **)g_ptr_array_free(a, FALSE);
}

/* amixer command line on the card and control found by snd_info_alsa() */
static char *amixer_cmd(const char *verb, const char *args) {
    char *q = g_shell_quote(g_alsa_ctl);
    char *cmd = g_alsa_card < 0
        ? g_strdup_printf("amixer -q %s %s %s", verb, q, args)
        : g_strdup_printf("amixer -q -c %d %s %s %s", g_alsa_card, verb, q,
            args);
    g_free(q);
    return cmd;
}

static SndInfo snd_info(void) {
    SndInfo s;
    memset(&s, 0, sizeof s);
    s.vol = -1;
    const char *info_argv[] = { "pactl", "info", NULL };
    char *info = run_capture(info_argv);
    g_snd_alsa = (info == NULL);
    if (!info)
        return snd_info_alsa();
    const char *ds = strstr(info, "Default Sink:");
    if (ds) {
        ds += 13;
        while (*ds == ' ' || *ds == '\t')
            ds++;
        size_t i = 0;
        while (*ds && *ds != '\n' && i < sizeof(s.sink) - 1)
            s.sink[i++] = *ds++;
        s.sink[i] = 0;
    }
    g_free(info);
    /* auto_null = PulseAudio running without any sound card */
    if (!s.sink[0] || !strcmp(s.sink, "auto_null"))
        return s;
    const char *list_argv[] = { "pactl", "list", "sinks", NULL };
    char *list = run_capture(list_argv);
    if (!list)
        return s;
    gboolean in_sink = FALSE;
    char **lines = g_strsplit(list, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        if (!strncmp(lines[i], "Sink #", 6)) {
            in_sink = FALSE;
        } else if (!strncmp(lines[i], "\tName: ", 7)) {
            in_sink = !strcmp(lines[i] + 7, s.sink);
        } else if (in_sink) {
            if (!strncmp(lines[i], "\tMute: ", 7))
                s.mute = !!strstr(lines[i], "yes");
            else if (!strncmp(lines[i], "\tVolume: ", 9)) {
                const char *pct = strchr(lines[i] + 9, '%');
                if (pct) {
                    const char *p = pct;
                    while (p > lines[i] && (*(p - 1) >= '0' && *(p - 1) <= '9'))
                        p--;
                    s.vol = atoi(p);
                    s.ok = TRUE;
                }
            }
        }
    }
    g_strfreev(lines);
    g_free(list);
    return s;
}

static void snd_set_vol(int pct) {
    if (g_snd_alsa) {
        char *args = g_strdup_printf("%d%% unmute", CLAMP(pct, 0, 100));
        char *cmd = amixer_cmd("sset", args);
        run_async(cmd);
        g_free(cmd);
        g_free(args);
        return;
    }
    /* Unmute first: PA keeps mute independent from volume, so a bare
     * set-sink-volume on a muted sink changes the slider but stays silent. */
    char *cmd = g_strdup_printf(
        "sh -c 'pactl set-sink-mute @DEFAULT_SINK@ 0 2>/dev/null; "
        "pactl set-sink-volume @DEFAULT_SINK@ %d%% 2>/dev/null'",
        CLAMP(pct, 0, 100));
    run_async(cmd);
    g_free(cmd);
}

static void snd_mute_toggle(void) {
    /* No shell here (g_spawn_command_line_async): no redirection. */
    if (g_snd_alsa) {
        char *cmd = amixer_cmd("sset", "toggle");
        run_async(cmd);
        g_free(cmd);
        return;
    }
    run_async("pactl set-sink-mute @DEFAULT_SINK@ toggle");
}

/* ---------- Brightness (sysfs backlight, group video) ---------- */

typedef struct {
    gboolean present;
    char dev[64];
    int pct;                    /* -1 if unknown */
} BlInfo;

/* Backlight device into buf, FALSE if none (desktop, VM). Any driver
 * (intel_backlight, amdgpu_bl0, nvidia_0, acpi_video0…); when a laptop
 * exposes several, pick by sysfs `type` like gnome-settings-daemon:
 * firmware > platform > raw. */
static gboolean bl_dev(char *buf, size_t len) {
    static const char *order[] = { "firmware", "platform", "raw" };
    DIR *d = opendir(SYS_BL);
    if (!d)
        return FALSE;
    int best = 99;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char *tp = g_build_filename(SYS_BL, e->d_name, "type", NULL);
        char *t = read_first_line(tp);
        int rank = 3;               /* unknown type: last resort */
        for (int i = 0; t && i < 3; i++)
            if (!strcmp(t, order[i]))
                rank = i;
        if (rank < best) {
            best = rank;
            g_strlcpy(buf, e->d_name, len);
        }
        g_free(tp);
        g_free(t);
    }
    closedir(d);
    return best < 99;
}

/* Read a backlight attribute as int, -1 if unreadable. */
static int bl_read(const char *dev, const char *attr) {
    char *p = g_build_filename(SYS_BL, dev, attr, NULL);
    char *v = read_first_line(p);
    int n = v ? atoi(v) : -1;
    g_free(p);
    g_free(v);
    return n;
}

static BlInfo bl_info(void) {
    BlInfo b;
    memset(&b, 0, sizeof b);
    b.pct = -1;
    b.present = bl_dev(b.dev, sizeof b.dev);
    if (!b.present)
        return b;
    int cur = bl_read(b.dev, "brightness");
    int max = bl_read(b.dev, "max_brightness");
    if (cur >= 0 && max > 0)
        b.pct = (cur * 100 + max / 2) / max;
    return b;
}

static void bl_set(int pct) {
    char dev[64];
    if (!bl_dev(dev, sizeof dev))
        return;
    int max = bl_read(dev, "max_brightness");
    if (max <= 0)
        return;
    /* slider floor is 5%: never write 0 (black screen on most panels) */
    int v = MAX(1, max * CLAMP(pct, 5, 100) / 100);
    /* group video can write it (udev rule shipped with cocon-ctrl). No
     * root fallback: a password dialog on each slider move is no good. */
    char *path = g_build_filename(SYS_BL, dev, "brightness", NULL);
    FILE *f = fopen(path, "w");
    gboolean done = f && fprintf(f, "%d\n", v) > 0;
    if (f && fclose(f) != 0)
        done = FALSE;
    if (!done)
        g_warning("cocon-ctrl: cannot write %s (not in group video?)", path);
    g_free(path);
}

/* ---------- Battery (sysfs, no acpi needed) ---------- */

typedef struct {
    gboolean present;
    int pct;                    /* -1 if unknown */
    char status[32];
} BatInfo;

#define SYS_PS "/sys/class/power_supply"

static char *bat_line(const char *dev, const char *file) {
    char *path = g_build_filename(SYS_PS, dev, file, NULL);
    char *l = read_first_line(path);
    g_free(path);
    return l;
}

/* The system battery: BAT0 on most laptops, BAT1 on others, the first by
 * name when there are two. Scope Device is a mouse or a keyboard: skipped. */
static BatInfo bat_info(void) {
    BatInfo b;
    memset(&b, 0, sizeof b);
    b.pct = -1;
    /* COCON_CTRL_TEST_BAT=PCT: fake a discharging battery (alert tests) */
    const char *tb = getenv("COCON_CTRL_TEST_BAT");
    if (tb && *tb) {
        b.present = TRUE;
        b.pct = CLAMP(atoi(tb), 0, 100);
        strcpy(b.status, "Discharging");
        return b;
    }
    GDir *d = g_dir_open(SYS_PS, 0, NULL);
    if (!d)
        return b;
    char *bat = NULL;
    const char *n;
    while ((n = g_dir_read_name(d))) {
        char *type = bat_line(n, "type"), *scope = bat_line(n, "scope");
        char *cap = bat_line(n, "capacity");
        if (cap && type && !strcmp(type, "Battery")
            && !(scope && !strcmp(scope, "Device"))
            && (!bat || strcmp(n, bat) < 0)) {
            g_free(bat);
            bat = g_strdup(n);
            /* some laptops say 101 or 102 % when full */
            b.pct = CLAMP(atoi(cap), 0, 100);
        }
        g_free(cap);
        g_free(scope);
        g_free(type);
    }
    g_dir_close(d);
    if (!bat)
        return b;
    b.present = TRUE;
    char *st = bat_line(bat, "status");
    g_strlcpy(b.status, st ? st : "Unknown", sizeof b.status);
    g_free(st);
    g_free(bat);
    return b;
}

/* Low battery alert (daemon only): a system notification at 15 %, a
 * more urgent one at 5 %, both kept on screen until closed or back on
 * AC (they expired unseen: 10 % to 5 % took 6 min on the VivoBook).
 * At 3 % a last notification and cocon-logout halt: its 5 s dialog
 * lets the user cancel, else the system powers off cleanly instead of
 * the battery cutting out. The panel poll reads the battery only while
 * shown, so the daemon checks it on its own timer.
 * Back on AC (any status but Discharging) closes it and re-arms.
 * Plain org.freedesktop.Notifications call, not GNotification: GIO sends
 * the icon as an image-path hint that mate-notification-daemon ignores,
 * only app_icon shows (like notify-send -i). */
#define BAT_LOW 15
#define BAT_CRIT 5
#define BAT_HALT 3
#define BAT_CHECK_S 60
#define NOTIFY_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"

static int g_bat_alerted;       /* threshold already notified, 0: none */
static guint32 g_bat_notif;     /* id of the notification shown, 0: none */

static void bat_notify(const char *icon, const char *title, const char *body,
                       gboolean crit) {
    GDBusConnection *bus = g_application_get_dbus_connection(G_APPLICATION(g_app));
    if (!bus)
        return;
    GVariantBuilder hints;
    g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&hints, "{sv}", "urgency", g_variant_new_byte(crit ? 2 : 1));
    GVariant *r = g_dbus_connection_call_sync(bus, NOTIFY_NAME, NOTIFY_PATH,
        NOTIFY_NAME, "Notify",
        g_variant_new("(susssasa{sv}i)", "Cocon Ctrl", g_bat_notif, icon,
                      title, body, NULL, &hints, 0),
        G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
    if (r) {
        g_variant_get(r, "(u)", &g_bat_notif);
        g_variant_unref(r);
    }
}

static void bat_notify_close(void) {
    GDBusConnection *bus = g_application_get_dbus_connection(G_APPLICATION(g_app));
    if (bus && g_bat_notif)
        g_dbus_connection_call(bus, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_NAME,
            "CloseNotification", g_variant_new("(u)", g_bat_notif),
            NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
    g_bat_notif = 0;
}

static gboolean on_bat_check(gpointer u) {
    (void)u;
    BatInfo b = bat_info();
    if (!b.present || b.pct < 0)
        return G_SOURCE_CONTINUE;
    if (strcmp(b.status, "Discharging") != 0) {
        bat_notify_close();
        g_bat_alerted = 0;
        return G_SOURCE_CONTINUE;
    }
    int level = b.pct <= BAT_HALT ? BAT_HALT : b.pct <= BAT_CRIT ? BAT_CRIT
              : b.pct <= BAT_LOW ? BAT_LOW : 0;
    if (!level || (g_bat_alerted && level >= g_bat_alerted))
        return G_SOURCE_CONTINUE;
    g_bat_alerted = level;
    gboolean crit = level <= BAT_CRIT;
    char *body = level == BAT_HALT
        ? g_strdup_printf(_("%d%% left, the system shuts down now."), b.pct)
        : g_strdup_printf(_("%d%% left, plug in the charger."), b.pct);
    bat_notify(crit ? "cocon-battery-caution" : "cocon-battery-low",
               crit ? _("Battery critically low") : _("Battery low"), body, crit);
    /* once per discharge: a cancelled dialog is not shown again until AC */
    if (level == BAT_HALT)
        run_async(getenv("COCON_CTRL_TEST_BAT") ? "cocon-logout halt --dry-run"
                                                : "cocon-logout halt");
    if (dbg())
        g_printerr("cocon-ctrl-debug: battery alert %d%% (level %d, id %u)\n",
                   b.pct, level, g_bat_notif);
    g_free(body);
    return G_SOURCE_CONTINUE;
}

/* ---------- Dark/light theme (ports slitaz-darkmode/apply.sh logic) ---------- */

/* Both modes write known values (the SliTaz-Dark / SliTaz-Light palettes):
 * a snapshot-and-restore scheme cannot work when the system already boots
 * in dark mode (nothing to restore). Panel colors are flipped pairwise. */
#define DARK_BG      "#1c1e22"
#define DARK_FG      "#e6e8ed"
#define DARK_BASE    "#15171b"
#define DARK_DESK_BG "#0b0d10"
#define LIGHT_BG     "#f2f3f5"
#define LIGHT_FG     "#2b2f36"
#define LIGHT_BASE   "#ffffff"
#define WALL_DARK    "/usr/share/cocon/wallpapers/slitaz-dark.jpg"
#define WALL_LIGHT   "/usr/share/cocon/wallpapers/slitaz-light.jpg"

static gboolean theme_available(void) {
    char *u = home_path(".themes/" THEME_DARK);
    gboolean ok = g_file_test(u, G_FILE_TEST_IS_DIR)
        || g_file_test("/usr/share/themes/" THEME_DARK, G_FILE_TEST_IS_DIR);
    g_free(u);
    return ok;
}

static gboolean theme_is_dark(void) {
    char *ini = home_path(".config/gtk-3.0/settings.ini");
    char *c = NULL;
    gsize len = 0;
    gboolean dark = FALSE;
    if (g_file_get_contents(ini, &c, &len, NULL) && c
        && strstr(c, "gtk-theme-name=")) {
        dark = !!strstr(c, "gtk-theme-name=" THEME_DARK);
    } else {
        /* fresh account: no choice saved yet, ask GTK for the theme in
         * use (lxsession xsettings or the system default) */
        GtkSettings *s = gtk_settings_get_default();
        char *name = NULL;
        if (s)
            g_object_get(s, "gtk-theme-name", &name, NULL);
        dark = name && g_str_has_prefix(name, THEME_DARK);
        g_free(name);
    }
    g_free(c);
    g_free(ini);
    return dark;
}

/* [desktop] keys of Cocon Files, saved per theme as <key>-dark and
 * <key>-light in the same group */
static const char *desk_keys[] = { "wallpaper", "wallpaper-mode", "background" };

static gboolean desk_slot_ok(GKeyFile *kf, const char *t) {
    char *k = g_strdup_printf("wallpaper-%s", t);
    char *m = g_strdup_printf("wallpaper-mode-%s", t);
    char *w = g_key_file_get_string(kf, "desktop", k, NULL);
    char *mode = g_key_file_get_string(kf, "desktop", m, NULL);
    /* a plain color needs no file; an image must still be there */
    gboolean ok = (mode && !strcmp(mode, "color"))
        || (w && *w && g_file_test(w, G_FILE_TEST_EXISTS));
    g_free(k);
    g_free(m);
    g_free(w);
    g_free(mode);
    return ok;
}

static void desk_switch(gboolean was_dark, gboolean dark) {
    const char *from = was_dark ? "dark" : "light";
    const char *to = dark ? "dark" : "light";
    char *lf = home_path(".config/cocon/files.conf");
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, lf, G_KEY_FILE_KEEP_COMMENTS, NULL);

    if (was_dark == dark) {
        /* same theme again: the desktop in use is already this one,
         * only a fresh account gets the default */
        if (g_key_file_has_key(kf, "desktop", "wallpaper", NULL))
            goto out;
    } else {
        for (int i = 0; i < 3; i++) {
            char *v = g_key_file_get_string(kf, "desktop", desk_keys[i], NULL);
            char *k = g_strdup_printf("%s-%s", desk_keys[i], from);
            if (v)
                g_key_file_set_string(kf, "desktop", k, v);
            g_free(k);
            g_free(v);
        }
    }

    if (was_dark != dark && desk_slot_ok(kf, to)) {
        for (int i = 0; i < 3; i++) {
            char *k = g_strdup_printf("%s-%s", desk_keys[i], to);
            char *v = g_key_file_get_string(kf, "desktop", k, NULL);
            if (v)
                g_key_file_set_string(kf, "desktop", desk_keys[i], v);
            g_free(k);
            g_free(v);
        }
    } else {
        /* default: packaged image first, the user theme copy as a
         * fallback for hand-installed themes */
        char *dark_wall = home_path(".themes/" THEME_DARK "/wallpaper/slitaz-dark.jpg");
        const char *wall = dark
            ? (g_file_test(WALL_DARK, G_FILE_TEST_EXISTS) ? WALL_DARK : dark_wall)
            : WALL_LIGHT;
        if (g_file_test(wall, G_FILE_TEST_EXISTS)) {
            g_key_file_set_string(kf, "desktop", "wallpaper", wall);
            g_key_file_set_string(kf, "desktop", "wallpaper-mode", "fill");
            g_key_file_set_string(kf, "desktop", "background",
                dark ? DARK_DESK_BG : "#000000");
        }
        g_free(dark_wall);
    }

    char *d = g_path_get_dirname(lf);
    g_mkdir_with_parents(d, 0755);
    g_key_file_save_to_file(kf, lf, NULL);
    g_free(d);
out:
    g_key_file_free(kf);
    g_free(lf);
}

/* ---------- Accent color ----------
 * The SliTaz themes paint their accent with one value, ACCENT_DEF, and a
 * darker shade, ACCENT_SHADE, and a lighter one, ACCENT_LIGHT (GTK2,
 * GTK3 and Openbox alike). Another
 * accent is a copy of the system theme in ~/.themes/<theme>-<rrggbb>
 * with those values replaced: GTK2 only looks in ~/.themes, GTK3 and
 * Openbox look there too. The new name is what makes running GTK apps
 * reload their theme (the same name again reloads nothing). The
 * warning_color line keeps the orange: a warning stays a warning. */
#define ACCENT_DEF   "#fcaf3e"
#define ACCENT_SHADE "#e89a2d"
#define ACCENT_LIGHT "#ffc56a"      /* hover of a suggested button, dark theme */
#define SEL_FG       "#1a1c20"      /* text on the accent, dark */

/* "#rrggbb" lowercased, NULL for the default accent */
static char *accent_get(void) {
    char *path = home_path(CTRL_CONF);
    GKeyFile *kf = g_key_file_new();
    char *a = NULL;
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
        a = g_key_file_get_string(kf, "theme", "accent", NULL);
    g_key_file_free(kf);
    g_free(path);
    if (a) {
        g_strstrip(a);
        char *l = g_ascii_strdown(a, -1);
        g_free(a);
        a = l;
        gboolean ok = strlen(a) == 7 && a[0] == '#';
        for (int i = 1; ok && i < 7; i++)
            ok = g_ascii_isxdigit(a[i]);
        if (!ok || !strcmp(a, ACCENT_DEF)) {
            g_free(a);
            a = NULL;
        }
    }
    return a;
}

static void accent_save(const char *hex) {
    char *path = home_path(CTRL_CONF);
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_string(kf, "theme", "accent", hex);
    g_key_file_save_to_file(kf, path, NULL);
    g_key_file_free(kf);
    g_free(dir);
    g_free(path);
}

/* The accent with its darker shade, the text color on it, and its ink:
 * the accent drawn as text or glyph (Openbox menu title, button hover),
 * half way to white on a dark theme when the accent is dark too. */
typedef struct { char acc[8], shade[8], light[8], fg[8], ink[8]; } Accent;

static void accent_colors(const char *acc, gboolean dark, Accent *a) {
    unsigned r, g, b;
    sscanf(acc + 1, "%2x%2x%2x", &r, &g, &b);
    unsigned luma = (r * 299 + g * 587 + b * 114) / 1000;
    g_strlcpy(a->acc, acc, 8);
    g_snprintf(a->shade, 8, "#%02x%02x%02x", r * 9 / 10, g * 9 / 10, b * 9 / 10);
    g_snprintf(a->light, 8, "#%02x%02x%02x", r + (255 - r) / 4, g + (255 - g) / 4,
               b + (255 - b) / 4);
    /* light accent (orange, green): dark text, else white */
    g_strlcpy(a->fg, luma > 140 ? SEL_FG : "#ffffff", 8);
    if (dark && luma < 120)
        g_snprintf(a->ink, 8, "#%02x%02x%02x", (r + 255) / 2, (g + 255) / 2, (b + 255) / 2);
    else
        g_strlcpy(a->ink, acc, 8);
}

static char *str_swap(const char *s, const char *from, const char *to) {
    char **v = g_strsplit(s, from, -1);
    char *r = g_strjoinv(to, v);
    g_strfreev(v);
    return r;
}

/* line by line: the accent and its shade everywhere but on warning_color,
 * the text on the accent where it is set */
static char *accent_text(const char *c, const Accent *a) {
    GString *gs = g_string_new(NULL);
    char **lines = g_strsplit(c, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char *l = g_strdup(lines[i]), *t;
        if (strstr(l, "text.color:") || strstr(l, "image.color:")) {
            t = str_swap(l, ACCENT_DEF, a->ink); g_free(l); l = t;
            t = str_swap(l, ACCENT_SHADE, a->ink); g_free(l); l = t;
        }
        if (!strstr(l, "warning_color")) {
            t = str_swap(l, ACCENT_DEF, a->acc); g_free(l); l = t;
            t = str_swap(l, ACCENT_SHADE, a->shade); g_free(l); l = t;
            t = str_swap(l, ACCENT_LIGHT, a->light); g_free(l); l = t;
        }
        if (strstr(l, "selected_fg_color") || strstr(l, "menu.items.active.text.color")) {
            t = str_swap(l, SEL_FG, a->fg); g_free(l); l = t;
        }
        g_string_append(gs, l);
        if (lines[i + 1])
            g_string_append_c(gs, '\n');
        g_free(l);
    }
    g_strfreev(lines);
    return g_string_free(gs, FALSE);
}

/* copy a theme tree, recoloring its text files (css, gtkrc, themerc) */
static void accent_copy(const char *src, const char *dst, const Accent *a) {
    GDir *d = g_dir_open(src, 0, NULL);
    const char *n;
    if (!d)
        return;
    g_mkdir_with_parents(dst, 0755);
    while ((n = g_dir_read_name(d))) {
        char *s = g_build_filename(src, n, NULL), *t = g_build_filename(dst, n, NULL);
        if (g_file_test(s, G_FILE_TEST_IS_DIR)) {
            accent_copy(s, t, a);
        } else {
            char *c = NULL;
            gsize len = 0;
            if (g_file_get_contents(s, &c, &len, NULL)) {
                if (g_str_has_suffix(n, ".css") || !strcmp(n, "gtkrc")
                    || !strcmp(n, "themerc")) {
                    char *r = accent_text(c, a);
                    g_file_set_contents(t, r, -1, NULL);
                    g_free(r);
                } else {
                    g_file_set_contents(t, c, len, NULL);
                }
                g_free(c);
            }
        }
        g_free(s);
        g_free(t);
    }
    g_dir_close(d);
}

static void tree_remove(const char *path) {
    GDir *d = g_dir_open(path, 0, NULL);
    const char *n;
    if (d) {
        while ((n = g_dir_read_name(d))) {
            char *p = g_build_filename(path, n, NULL);
            if (g_file_test(p, G_FILE_TEST_IS_DIR) && !g_file_test(p, G_FILE_TEST_IS_SYMLINK))
                tree_remove(p);
            else
                g_unlink(p);
            g_free(p);
        }
        g_dir_close(d);
    }
    g_rmdir(path);
}

/* <base>-<6 hex digits>: a theme of ours */
static gboolean accent_theme_dir(const char *n) {
    const char *base[] = { THEME_DARK "-", THEME_LIGHT "-" };
    for (int b = 0; b < 2; b++) {
        size_t bl = strlen(base[b]);
        if (strncmp(n, base[b], bl) || strlen(n + bl) != 6)
            continue;
        for (int i = 0; i < 6; i++)
            if (!g_ascii_isxdigit(n[bl + i]))
                return FALSE;
        return TRUE;
    }
    return FALSE;
}

/* The theme name for a mode with the accent of ctrl.conf: generates the
 * user copy, drops the ones of other accents. */
static char *theme_name(gboolean dark) {
    const char *base = dark ? THEME_DARK : THEME_LIGHT;
    char *acc = accent_get();
    char *name = g_strdup(base);
    char *sys = g_build_filename("/usr/share/themes", base, NULL);
    char *themes = home_path(".themes");
    if (acc && g_file_test(sys, G_FILE_TEST_IS_DIR)) {
        g_free(name);
        name = g_strdup_printf("%s-%s", base, acc + 1);
        char *dst = g_build_filename(themes, name, NULL);
        Accent a;
        accent_colors(acc, dark, &a);
        accent_copy(sys, dst, &a);
        g_free(dst);
    }
    GDir *d = g_dir_open(themes, 0, NULL);
    const char *n;
    while (d && (n = g_dir_read_name(d))) {
        if (accent_theme_dir(n) && strcmp(n, name)) {
            char *p = g_build_filename(themes, n, NULL);
            tree_remove(p);
            g_free(p);
        }
    }
    if (d)
        g_dir_close(d);
    g_free(themes);
    g_free(sys);
    g_free(acc);
    return name;
}

/* rc.xml: <name> of a SliTaz theme, accent suffix or not ("SliTaz" is
 * the classic theme, turned dark only) */
static void ob_theme_set(const char *ob, gboolean dark, const char *T) {
    char *c = NULL;
    if (!g_file_get_contents(ob, &c, NULL, NULL))
        return;
    GRegex *re = g_regex_new(dark
        ? "<name>SliTaz(-Dark|-Light)?(-[0-9a-fA-F]{6})?</name>"
        : "<name>SliTaz-(Dark|Light)(-[0-9a-fA-F]{6})?</name>", 0, 0, NULL);
    char *to = g_strdup_printf("<name>%s</name>", T);
    char *r = g_regex_replace_literal(re, c, -1, 0, to, 0, NULL);
    if (r && strcmp(r, c))
        g_file_set_contents(ob, r, -1, NULL);
    g_free(r);
    g_free(to);
    g_regex_unref(re);
    g_free(c);
}

static void theme_apply(gboolean dark) {
    char *T = theme_name(dark);
    const char *I = dark ? ICONS_DARK : ICONS_LIGHT;
    /* read before settings.ini is rewritten: the wallpaper slots need
     * the theme we leave */
    gboolean was_dark = theme_is_dark();

    /* GTK2 */
    char *gtk2 = home_path(".gtkrc-2.0");
    {
        /* rewrite both keys deterministically via ensure-style edit */
        char *c = NULL;
        gsize len = 0;
        if (g_file_get_contents(gtk2, &c, &len, NULL) && c) {
            GString *gs = g_string_new(NULL);
            gboolean has_t = FALSE, has_i = FALSE;
            char **lines = g_strsplit(c, "\n", -1);
            for (int i = 0; lines[i]; i++) {
                if (!lines[i][0] && !lines[i + 1])
                    continue; /* trailing empty from final newline */
                if (!strncmp(lines[i], "gtk-theme-name=", 15)) {
                    g_string_append_printf(gs, "gtk-theme-name=\"%s\"\n", T);
                    has_t = TRUE;
                } else if (!strncmp(lines[i], "gtk-icon-theme-name=", 20)) {
                    g_string_append_printf(gs, "gtk-icon-theme-name=\"%s\"\n", I);
                    has_i = TRUE;
                } else {
                    g_string_append(gs, lines[i]);
                    g_string_append_c(gs, '\n');
                }
            }
            if (!has_t)
                g_string_append_printf(gs, "gtk-theme-name=\"%s\"\n", T);
            if (!has_i)
                g_string_append_printf(gs, "gtk-icon-theme-name=\"%s\"\n", I);
            g_file_set_contents(gtk2, gs->str, -1, NULL);
            g_strfreev(lines);
            g_string_free(gs, TRUE);
        } else {
            char *init = g_strdup_printf(
                "gtk-theme-name=\"%s\"\ngtk-icon-theme-name=\"%s\"\n", T, I);
            g_file_set_contents(gtk2, init, -1, NULL);
            g_free(init);
        }
        g_free(c);
    }
    g_free(gtk2);

    /* GTK3 */
    char *ini = home_path(".config/gtk-3.0/settings.ini");
    file_ensure_key(ini, "gtk-theme-name", T, TRUE);
    file_ensure_key(ini, "gtk-icon-theme-name", I, FALSE);
    file_ensure_key(ini, "gtk-application-prefer-dark-theme",
        dark ? "1" : "0", FALSE);
    g_free(ini);

    /* LXDE xsettings: lxsession reads the sNet keys from [GTK] only,
     * so the keys are rewritten in place there (and any stray copy in
     * another section dropped); appended at the end of the file they
     * would land in the last section and be ignored by `lxsession -r`. */
    char *desk = home_path(".config/lxsession/LXDE/desktop.conf");
    if (g_file_test(desk, G_FILE_TEST_EXISTS)) {
        char *tn = g_strdup_printf("sNet/ThemeName=%s", T);
        char *in = g_strdup_printf("sNet/IconThemeName=%s", I);
        char *c = NULL;
        gsize len = 0;
        if (g_file_get_contents(desk, &c, &len, NULL) && c) {
            GString *gs = g_string_new(NULL);
            char **lines = g_strsplit(c, "\n", -1);
            gboolean in_gtk = FALSE, has_gtk = FALSE, done_t = FALSE, done_i = FALSE;
            for (int i = 0; lines[i]; i++) {
                const char *l = lines[i];
                if (!l[0] && !lines[i + 1])
                    continue; /* trailing empty from final newline */
                if (l[0] == '[') {
                    if (in_gtk) { /* leaving [GTK]: add what was missing */
                        if (!done_t) { g_string_append(gs, tn); g_string_append_c(gs, '\n'); done_t = TRUE; }
                        if (!done_i) { g_string_append(gs, in); g_string_append_c(gs, '\n'); done_i = TRUE; }
                    }
                    in_gtk = !strcmp(l, "[GTK]");
                    if (in_gtk) has_gtk = TRUE;
                    g_string_append(gs, l);
                    g_string_append_c(gs, '\n');
                    continue;
                }
                if (!strncmp(l, "sNet/ThemeName=", 15)) {
                    if (in_gtk && !done_t) { g_string_append(gs, tn); g_string_append_c(gs, '\n'); done_t = TRUE; }
                    continue; /* stray copies elsewhere are dropped */
                }
                if (!strncmp(l, "sNet/IconThemeName=", 19)) {
                    if (in_gtk && !done_i) { g_string_append(gs, in); g_string_append_c(gs, '\n'); done_i = TRUE; }
                    continue;
                }
                g_string_append(gs, l);
                g_string_append_c(gs, '\n');
            }
            if (in_gtk) { /* [GTK] was the last section */
                if (!done_t) { g_string_append(gs, tn); g_string_append_c(gs, '\n'); done_t = TRUE; }
                if (!done_i) { g_string_append(gs, in); g_string_append_c(gs, '\n'); done_i = TRUE; }
            }
            if (!has_gtk) {
                g_string_append(gs, "\n[GTK]\n");
                g_string_append(gs, tn); g_string_append_c(gs, '\n');
                g_string_append(gs, in); g_string_append_c(gs, '\n');
            }
            g_file_set_contents(desk, gs->str, -1, NULL);
            g_strfreev(lines);
            g_string_free(gs, TRUE);
        }
        g_free(c);
        g_free(tn);
        g_free(in);
    }
    g_free(desk);

    /* Openbox window theme. No user rc.xml (none in /etc/skel): openbox
     * reads the system one, so copy it first, `openbox --reconfigure`
     * below then picks the user file. */
    char *ob = home_path(".config/openbox/rc.xml");
    const char * const *sys = g_get_system_config_dirs();
    for (int i = 0; !g_file_test(ob, G_FILE_TEST_EXISTS) && sys[i]; i++) {
        char *so = g_build_filename(sys[i], "openbox", "rc.xml", NULL);
        char *c = NULL;
        gsize len = 0;
        if (g_file_get_contents(so, &c, &len, NULL)) {
            char *d = g_path_get_dirname(ob);
            g_mkdir_with_parents(d, 0700);
            g_file_set_contents(ob, c, len, NULL);
            g_free(d);
        }
        g_free(c);
        g_free(so);
    }
    ob_theme_set(ob, dark, T);
    g_free(ob);

    /* lxpanel colors (flip exact known values both ways, touch nothing else) */
    char *panel = home_path(".config/lxpanel/slitaz/panels/panel");
    if (dark) {
        file_replace(panel, "tintcolor=#222222", "tintcolor=" DARK_BG);
        file_replace(panel, "tintcolor=#33230D", "tintcolor=" DARK_BG);
        file_replace(panel, "tintcolor=#14161a", "tintcolor=" DARK_BG);
        file_replace(panel, "tintcolor=" LIGHT_BG, "tintcolor=" DARK_BG);
        file_replace(panel, "fontcolor=#cfcfcf", "fontcolor=" DARK_FG);
        file_replace(panel, "fontcolor=" LIGHT_FG, "fontcolor=" DARK_FG);
        file_replace(panel, "Color1=#6d7380", "Color1=#cfcfcf");
        file_replace(panel, "Color2=#4a5060", "Color2=#b5b5b5");
        file_replace(panel, "  background=1", "  background=0");
    } else {
        file_replace(panel, "tintcolor=" DARK_BG, "tintcolor=" LIGHT_BG);
        file_replace(panel, "fontcolor=" DARK_FG, "fontcolor=" LIGHT_FG);
        file_replace(panel, "Color1=#cfcfcf", "Color1=#6d7380");
        file_replace(panel, "Color2=#b5b5b5", "Color2=#4a5060");
    }
    g_free(panel);

    /* Wallpaper: Cocon Files only (it watches its files.conf and redraws
     * the desktop). Each theme keeps its own desktop: switching saves the
     * one in use under the theme we leave and brings back the one of the
     * new theme, else the SliTaz default. */
    char *lxf = g_find_program_in_path("cocon-files");
    if (lxf)
        desk_switch(was_dark, dark);
    g_free(lxf);

    /* TazTerm: its own light/dark themes, new windows pick it up */
    {
        char *tt = home_path(".config/tazterm/tazterm.conf");
        if (g_file_test(tt, G_FILE_TEST_EXISTS)) {
            GKeyFile *kf = g_key_file_new();
            if (g_key_file_load_from_file(kf, tt, G_KEY_FILE_KEEP_COMMENTS, NULL)) {
                g_key_file_set_string(kf, "terminal", "theme",
                    dark ? "slitaz" : "slitaz-light");
                g_key_file_save_to_file(kf, tt, NULL);
            }
            g_key_file_free(kf);
        }
        g_free(tt);
    }

    /* Sakura: known values for both modes */
    {
        const char *sak_fore = dark ? DARK_FG : LIGHT_FG;
        const char *sak_back = dark ? DARK_BASE : LIGHT_BASE;
        char *sak = home_path(".config/sakura/sakura.conf");
        if (g_file_test(sak, G_FILE_TEST_EXISTS)) {
            char *c = NULL;
            gsize len = 0;
            if (g_file_get_contents(sak, &c, &len, NULL) && c) {
                GString *gs = g_string_new(NULL);
                char **lines = g_strsplit(c, "\n", -1);
                for (int j = 0; lines[j]; j++) {
                    if (!lines[j][0] && !lines[j + 1])
                        continue; /* trailing empty from final newline */
                    if (!strncmp(lines[j], "forecolor=", 10))
                        g_string_append_printf(gs, "forecolor=%s\n", sak_fore);
                    else if (!strncmp(lines[j], "backcolor=", 10))
                        g_string_append_printf(gs, "backcolor=%s\n", sak_back);
                    else {
                        g_string_append(gs, lines[j]);
                        g_string_append_c(gs, '\n');
                    }
                }
                g_file_set_contents(sak, gs->str, -1, NULL);
                g_strfreev(lines);
                g_string_free(gs, TRUE);
            }
            g_free(c);
        }
        g_free(sak);
    }

    /* Live reload (best effort, like apply.sh). Skipped in staging mode:
     * these talk to the real session whatever $HOME says. */
    g_free(T);
    if (getenv("COCON_CTRL_TEST_THEME"))
        return;
    /* xsettings first (theme + icon theme: cocon-session follows
     * settings.ini, lxsession in LXDE reads desktop.conf), give GTK
     * clients a moment to pick them up, then the window manager and the
     * panel */
    run_async("sh -c 'cocon-session --reload 2>/dev/null"
        " || lxsession -r 2>/dev/null || true"
        "; sleep 1"
        "; openbox --reconfigure 2>/dev/null || true"
        "; lxpanelctl restart 2>/dev/null || true'");
}

/* ---------- show / hide / toggle ---------- */

static void ctrl_hide(void) {
    DBG("hide\n");
    if (g_win && gtk_widget_is_visible(g_win))
        gtk_widget_hide(g_win);
}

/* panel.conf [panel]: where the panel sits and its height */
static void panel_bottom_read(gboolean *bottom, int *height) {
    *bottom = FALSE;
    *height = 30;
    char *path = g_build_filename(g_get_user_config_dir(), "cocon", "panel.conf", NULL);
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
        g_key_file_load_from_file(kf, "/etc/xdg/cocon/panel.conf", G_KEY_FILE_NONE, NULL);
    g_free(path);
    GError *e = NULL;
    gboolean b = g_key_file_get_boolean(kf, "panel", "bottom", &e);
    if (e) g_error_free(e); else *bottom = b;
    e = NULL;
    int h = g_key_file_get_integer(kf, "panel", "height", &e);
    if (e) g_error_free(e); else *height = CLAMP(h, 24, 48);
    g_key_file_free(kf);
}

static int ctrl_y(const GdkRectangle *geo, int panel_h, int ctrl_h, gboolean bottom) {
    return bottom ? geo->y + geo->height - panel_h - ctrl_h - 4
                  : geo->y + panel_h + 4;
}

static void ctrl_position(void) {
    GdkDisplay *dpy = gdk_display_get_default();
    GdkMonitor *mon = dpy ? gdk_display_get_primary_monitor(dpy) : NULL;
    GdkRectangle geo = { 0, 0, 1920, 1080 };
    if (mon)
        gdk_monitor_get_geometry(mon, &geo);
    int w = PANEL_W, h = 100;
    gtk_window_get_size(GTK_WINDOW(g_win), &w, &h);
    if (w < 200)
        w = PANEL_W;
    gboolean bottom;
    int panel_h;
    panel_bottom_read(&bottom, &panel_h);
    gtk_window_move(GTK_WINDOW(g_win),
        geo.x + geo.width - w - 8, ctrl_y(&geo, panel_h, h, bottom));
}

static void ctrl_show(void) {
    DBG("show\n");
    refresh_stats();
    if (!gtk_widget_is_visible(g_win)) {
        gtk_widget_show_all(g_win);
        ctrl_position();
        gtk_window_present(GTK_WINDOW(g_win));
    }
    gtk_widget_grab_focus(g_win);
}

static void ctrl_toggle(void) {
    if (g_win && gtk_widget_is_visible(g_win))
        ctrl_hide();
    else
        ctrl_show();
}

/* thread-safe callback from the X11 thread */
static gboolean toggle_in_main(gpointer u) {
    (void)u;
    DBG("toggle\n");
    ctrl_toggle();
    return G_SOURCE_REMOVE;
}

/* ---------- stats refresh (2 s poll, fast local commands only) ---------- */

static void set_switch_blocked(GtkSwitch *sw, gboolean active) {
    g_syncing = TRUE;
    gtk_switch_set_active(sw, active);
    g_syncing = FALSE;
}

/* Row icons are cocon-icons tiles: same 64x64 frame for all, so a
 * plain icon at the row size lines them up. */
#define ROW_ICON_BOX 32
static void row_icon_set(GtkImage *img, const char *name) {
    gtk_image_set_from_icon_name(img, name, GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(img, ROW_ICON_BOX);
}

/* Sound row icon (the mixer button), set only when the state changes. */
static void snd_icon_set(const char *name) {
    static const char *cur;
    GtkWidget *img = gtk_bin_get_child(GTK_BIN(g_mute_btn));
    if (!img || (cur && !strcmp(cur, name)))
        return;
    row_icon_set(GTK_IMAGE(img), name);
    cur = name;
}

/* Dark row follows the mode: moon/sun icon + one-line state blurb. */
static void dark_row_sync(gboolean dark) {
    static int last = -1;
    if (last == (int)dark && g_dark_img)
        return;
    last = (int)dark;
    if (g_dark_img)
        row_icon_set(GTK_IMAGE(g_dark_img),
            dark ? "cocon-dark" : "cocon-light");
    if (g_dark_sub)
        gtk_label_set_text(GTK_LABEL(g_dark_sub),
            dark ? _("Easier on the eyes") : _("Bright and clear"));
}

/* Show/hide a row or box that depends on hardware. no_show_all keeps
 * ctrl_show()'s gtk_widget_show_all() from bringing a hidden one back. */
static void show_if(GtkWidget *w, gboolean on) {
    gtk_widget_set_no_show_all(w, !on);
    if (on && !gtk_widget_get_visible(w))
        gtk_widget_show_all(w);
    else if (!on)
        gtk_widget_hide(w);
}

/* ALSA control selector next to the Sound title: only without PulseAudio
 * (PA has its own default sink) and only when the card has more than one
 * playback volume. Filled once per card, then follows g_alsa_ctl. */
static void snd_ctl_sync(gboolean ok) {
    static int filled_card = -2;
    static int count;
    if (!g_ctl_combo)
        return;
    if (!ok || !g_snd_alsa) {
        show_if(g_ctl_combo, FALSE);
        return;
    }
    g_syncing = TRUE;
    if (filled_card != g_alsa_card) {
        filled_card = g_alsa_card;
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(g_ctl_combo));
        char **ctls = snd_alsa_controls();
        count = ctls ? (int)g_strv_length(ctls) : 0;
        for (int i = 0; i < count; i++)
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(g_ctl_combo),
                ctls[i], ctls[i]);
        g_strfreev(ctls);
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(g_ctl_combo), g_alsa_ctl);
    g_syncing = FALSE;
    show_if(g_ctl_combo, count > 1);
}

/* Network stat: IP address, link details in the tooltip */
static void net_stat_set(const char *t, const char *tip) {
    gtk_label_set_text(GTK_LABEL(g_st_net), t);
    gtk_widget_set_tooltip_text(g_st_net, tip);
}

static void refresh_stats(void) {
    /* Wi-Fi row: hidden without Wi-Fi hardware */
    WifiInfo w = wifi_info();
    char *wtxt = NULL;
    if (w.up && w.essid[0]) {
        int pct = (w.qual_max > 0) ? w.qual * 100 / w.qual_max : -1;
        wtxt = (pct >= 0)
            ? g_strdup_printf(_("%s · %d%%"), w.essid, pct)
            : g_strdup(w.essid);
    } else {
        wtxt = g_strdup(w.up ? _("On") : _("Off"));
    }
    show_if(g_wifi_row, w.present);
    gtk_label_set_text(GTK_LABEL(g_wifi_sub), wtxt);
    set_switch_blocked(GTK_SWITCH(g_sw_wifi), w.up);

    /* Network stat: IP of the default route interface (Wi-Fi or wired),
     * the link itself in the tooltip */
    char rif[32], ip[INET_ADDRSTRLEN];
    if (!net_default_iface(rif, sizeof rif)) {
        net_stat_set(_("Offline"), NULL);
    } else {
        char *link;
        if (w.present && !strcmp(rif, w.iface)) {
            link = g_strdup(wtxt);
        } else {
            char *sp = g_build_filename(SYS_NET, rif, "speed", NULL);
            char *spd = read_first_line(sp);
            int mbps = spd ? atoi(spd) : -1;
            link = (mbps >= 1000 && mbps % 1000 == 0)
                ? g_strdup_printf(_("Wired · %d Gb/s"), mbps / 1000)
                : (mbps > 0) ? g_strdup_printf(_("Wired · %d Mb/s"), mbps)
                : g_strdup(_("Wired"));
            g_free(spd);
            g_free(sp);
        }
        char *tip = g_strdup_printf("%s · %s", rif, link);
        net_stat_set(net_ipv4(rif, ip, sizeof ip) ? ip : link, tip);
        g_free(tip);
        g_free(link);
    }
    g_free(wtxt);

    /* Memory stat */
    long used, total;
    if (mem_info(&used, &total)) {
        char *t = g_strdup_printf(_("%.1f / %.1f GB"),
            used / 1048576.0, total / 1048576.0);
        gtk_label_set_text(GTK_LABEL(g_st_mem), t);
        gtk_widget_set_tooltip_text(g_st_mem, t);
        g_free(t);
    }

    /* Bluetooth: freeze lifts early once the backend reports the
     * wanted state, 12 s max (bluetoothd startup). */
    {
        BtInfo bi = bt_info();
        gboolean settled = g_get_monotonic_time() >= g_bt_settle_until;
        if (!settled && bi.usable && (bi.on == (gboolean)g_bt_want))
            settled = TRUE;
        if (settled) {
            g_bt_want = -1;
            show_if(g_bt_row, bi.present);
            if (!bi.present) {
                /* no adapter: row hidden */
            } else if (!bi.usable) {
                gtk_widget_set_sensitive(g_sw_bt, FALSE);
                gtk_widget_set_sensitive(g_bt_dev_btn, FALSE);
                set_switch_blocked(GTK_SWITCH(g_sw_bt), bi.on);
                gtk_label_set_text(GTK_LABEL(g_bt_sub),
                    bi.on ? _("On") : _("Off"));
            } else {
                gtk_widget_set_sensitive(g_sw_bt, TRUE);
                gtk_widget_set_sensitive(g_bt_dev_btn, bi.on);
                set_switch_blocked(GTK_SWITCH(g_sw_bt), bi.on);
                if (bi.on && bi.addr[0])
                    gtk_label_set_text(GTK_LABEL(g_bt_sub), bi.addr);
                else
                    gtk_label_set_text(GTK_LABEL(g_bt_sub),
                        bi.on ? _("On") : _("Off"));
            }
        }
    }

    /* Sound */
    SndInfo s = snd_info();
    gtk_widget_set_sensitive(g_vol_scale, s.ok);
    gtk_widget_set_sensitive(g_mute_btn, s.ok);
    if (!s.ok) {
        gtk_label_set_text(GTK_LABEL(g_vol_label), _("No sound device"));
        snd_icon_set("cocon-sound-muted");
    }
    if (s.ok) {
        char *t = s.mute ? g_strdup(_("Muted"))
            : g_strdup_printf(_("%d%%"), s.vol);
        gtk_label_set_text(GTK_LABEL(g_vol_label), t);
        g_free(t);
        snd_icon_set(s.mute ? "cocon-sound-muted" : "cocon-sound");
        g_syncing = TRUE;
        gtk_range_set_value(GTK_RANGE(g_vol_scale), s.vol);
        g_syncing = FALSE;
    }
    snd_ctl_sync(s.ok);

    /* Brightness: row hidden without backlight, slider left alone while
     * a drag is pending */
    BlInfo l = bl_info();
    show_if(g_bl_row, l.present);
    if (l.present && l.pct >= 0 && g_pending_bl < 0) {
        char *t = g_strdup_printf(_("%d%%"), l.pct);
        gtk_label_set_text(GTK_LABEL(g_bl_label), t);
        g_free(t);
        g_syncing = TRUE;
        gtk_range_set_value(GTK_RANGE(g_bl_scale), l.pct);
        g_syncing = FALSE;
    }

    /* Battery */
    BatInfo b = bat_info();
    show_if(g_box_bat, b.present);
    if (b.present) {
        const char *st = !strcmp(b.status, "Charging") ? _("Charging")
            : !strcmp(b.status, "Discharging") ? _("Discharging")
            : !strcmp(b.status, "Full") ? _("Full") : _("Unknown");
        char *t = (b.pct >= 0)
            ? g_strdup_printf(_("%d%% · %s"), b.pct, st)
            : g_strdup(st);
        gtk_label_set_text(GTK_LABEL(g_st_bat), t);
        g_free(t);
    }

    /* Theme switch follows reality */
    gboolean dark = theme_is_dark();
    set_switch_blocked(GTK_SWITCH(g_sw_dark), dark);
    dark_row_sync(dark);
}

static gboolean on_poll(gpointer u) {
    (void)u;
    if (g_win && gtk_widget_is_visible(g_win))
        refresh_stats();
    return G_SOURCE_CONTINUE;
}

/* One-shot variant for delayed resyncs: on_poll() returns CONTINUE, so
 * scheduling it directly leaves a permanent extra timer per call. */
static gboolean on_poll_once(gpointer u) {
    on_poll(u);
    return G_SOURCE_REMOVE;
}

/* ---------- UI actions ---------- */

static void on_networks_clicked(GtkButton *b, gpointer u);

/* Back to off once GTK is done with the click: a reset inside the
 * notify::active handler is delivered after it, when g_syncing is
 * already FALSE, and turned Wi-Fi off (bug #1082). */
static gboolean wifi_switch_reset(gpointer sw) {
    set_switch_blocked(GTK_SWITCH(sw), FALSE);
    return G_SOURCE_REMOVE;
}

static void on_wifi_toggled(GObject *sw, GParamSpec *ps, gpointer u) {
    (void)ps;
    (void)u;
    if (g_syncing)
        return;
    gboolean on = gtk_switch_get_active(GTK_SWITCH(sw));
    if (on && wifi_no_network()) {
        /* Nothing to connect to yet: the list, not a switch that
         * falls back to off */
        g_idle_add(wifi_switch_reset, sw);
        on_networks_clicked(NULL, NULL);
        return;
    }
    /* Off while Wi-Fi is not up: nothing to stop, and network.sh stop
     * would take every interface down */
    if (!on && !wifi_info().up)
        return;
    wifi_set(on);
}

static void on_networks_clicked(GtkButton *b, gpointer u) {
    (void)b;
    (void)u;
    /* trame-gui only changes settings as root, like its menu entry */
    char *cmd = g_strdup_printf("%s trame-gui wifi", su_cmd());
    run_async(cmd);
    g_free(cmd);
    ctrl_hide();
}

static void on_bt_toggled(GObject *sw, GParamSpec *ps, gpointer u) {
    (void)ps;
    (void)u;
    if (g_syncing)
        return;
    gboolean on = gtk_switch_get_active(GTK_SWITCH(sw));
    bt_set(on);
    /* power on starts bluetoothd: backend needs up to ~10 s. Freeze the
     * BT row meanwhile so the 2 s poll doesn't flicker the switch back,
     * and show the intent optimistically. The freeze lifts as soon as
     * the backend reports the wanted state (address shows up then). */
    g_bt_want = on;
    g_bt_settle_until = g_get_monotonic_time() + 12 * G_TIME_SPAN_SECOND;
    gtk_label_set_text(GTK_LABEL(g_bt_sub), on ? _("On") : _("Off"));
}

static void on_dark_toggled(GObject *sw, GParamSpec *ps, gpointer u) {
    (void)ps;
    (void)u;
    if (g_syncing)
        return;
    gboolean dark = gtk_switch_get_active(GTK_SWITCH(sw));
    theme_apply(dark);
    dark_row_sync(dark);
    /* panel restart steals focus; resync after it settles */
    g_timeout_add_seconds(3, on_poll_once, NULL);
}

static gboolean apply_pending_vol(gpointer u) {
    (void)u;
    g_vol_timer = 0;
    if (g_pending_vol >= 0) {
        /* Dragging the slider always unmutes first: otherwise a muted
         * sink stays silent whatever the slider shows (PA keeps mute
         * independent from volume). */
        snd_set_vol(g_pending_vol);
        g_pending_vol = -1;
        /* resync icon/label once PA applied it */
        g_timeout_add(500, on_poll_once, NULL);
    }
    return G_SOURCE_REMOVE;
}

static gboolean apply_pending_bl(gpointer u) {
    (void)u;
    g_bl_timer = 0;
    if (g_pending_bl >= 0) {
        bl_set(g_pending_bl);
        g_pending_bl = -1;
    }
    return G_SOURCE_REMOVE;
}

static void on_bl_changed(GtkRange *r, gpointer u) {
    (void)u;
    if (g_syncing)
        return;
    g_pending_bl = (int)gtk_range_get_value(r);
    char *t = g_strdup_printf(_("%d%%"), g_pending_bl);
    gtk_label_set_text(GTK_LABEL(g_bl_label), t);
    g_free(t);
    if (g_bl_timer)
        g_source_remove(g_bl_timer);
    g_bl_timer = g_timeout_add(VOL_DEBOUNCE_MS, apply_pending_bl, NULL);
}

/* Packages / System / Monitor buttons: launch the stock .desktop entry
 * (same Exec as the menu, e.g. `tazbox su spk-gui`), then close the panel. With
 * cocon-su installed, `tazbox su CMD` entries run `cocon-su CMD`. */
static void on_app_clicked(GtkButton *b, gpointer u) {
    (void)b;
    GError *err = NULL;
    const char *cl = g_app_info_get_commandline(G_APP_INFO(u));
    if (cl && g_str_has_prefix(cl, "tazbox su ") && strcmp(su_cmd(), "tazbox su")) {
        char *cmd = g_strdup_printf("%s %s", su_cmd(), cl + 10);
        run_async(cmd);
        g_free(cmd);
    } else if (!g_app_info_launch(G_APP_INFO(u), NULL, NULL, &err)) {
        g_warning("cocon-ctrl: launch failed: %s", err ? err->message : "?");
        g_clear_error(&err);
    }
    ctrl_hide();
}

/* Launcher button for a .desktop id, NULL if the app is not installed. */
static GtkWidget *app_button(const char *desktop_id, const char *label) {
    GDesktopAppInfo *ai = g_desktop_app_info_new(desktop_id);
    if (!ai)
        return NULL;
    GtkWidget *b = gtk_button_new_with_label(label);
    GIcon *ic = g_app_info_get_icon(G_APP_INFO(ai));
    if (ic) {
        GtkWidget *img = gtk_image_new_from_gicon(ic, GTK_ICON_SIZE_BUTTON);
        gtk_button_set_image(GTK_BUTTON(b), img);
        gtk_button_set_always_show_image(GTK_BUTTON(b), TRUE);
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "sess");
    /* ai lives as long as the button */
    g_object_set_data_full(G_OBJECT(b), "appinfo", ai, g_object_unref);
    g_signal_connect(b, "clicked", G_CALLBACK(on_app_clicked), ai);
    return b;
}

/* Pick the ALSA control: saved in ctrl.conf, slider resynced on it */
static void on_ctl_changed(GtkComboBox *c, gpointer u) {
    (void)u;
    const char *id = gtk_combo_box_get_active_id(c);
    if (g_syncing || !id || !strcmp(id, g_alsa_ctl))
        return;
    g_strlcpy(g_alsa_pref, id, sizeof g_alsa_pref);
    g_strlcpy(g_alsa_ctl, id, sizeof g_alsa_ctl);
    snd_conf_save();
    refresh_stats();
}

static void on_vol_changed(GtkRange *r, gpointer u) {
    (void)u;
    if (g_syncing)
        return;
    g_pending_vol = (int)gtk_range_get_value(r);
    char *t = g_strdup_printf(_("%d%%"), g_pending_vol);
    gtk_label_set_text(GTK_LABEL(g_vol_label), t);
    g_free(t);
    /* optimistic unmute icon (confirmed by the 500 ms resync) */
    snd_icon_set("cocon-sound");
    if (g_vol_timer)
        g_source_remove(g_vol_timer);
    g_vol_timer = g_timeout_add(VOL_DEBOUNCE_MS, apply_pending_vol, NULL);
}

/* Run `cmd` (a plain command line, no shell metas) in the user's terminal:
 * the SliTaz `terminal` wrapper (TERMINAL= in applications.conf, tazterm
 * by default), xterm as a fallback. */
static void open_in_terminal(const char *cmd) {
    char *prog = g_find_program_in_path("terminal");
    if (!prog)
        prog = g_find_program_in_path("xterm");
    if (prog) {
        char *line = g_strdup_printf("%s -e %s", prog, cmd);
        run_async(line);
        g_free(line);
        g_free(prog);
    } else {
        g_warning("cocon-ctrl: no terminal found for '%s'", cmd);
    }
}

static void on_mixer_clicked(GtkButton *b, gpointer u) {
    (void)b;
    (void)u;
    if (!g_find_program_in_path("alsamixer")) {
        g_warning("cocon-ctrl: alsamixer not found");
        return;
    }
    open_in_terminal("alsamixer");
    ctrl_hide();
}

static void on_bt_devices_clicked(GtkButton *b, gpointer u) {
    (void)b;
    (void)u;
    /* Pairing UI: trame-gui on its Bluetooth page, as root (pair and
     * connect need it), same launcher as the helper */
    char *p = g_find_program_in_path("trame-gui");
    if (!p) {
        g_warning("cocon-ctrl: trame-gui not found");
        return;
    }
    g_free(p);
    char *cmd = g_strdup_printf("%s trame-gui bluetooth", su_cmd());
    run_async(cmd);
    g_free(cmd);
    ctrl_hide();
}

static gboolean on_mixer_button_press(GtkWidget *w, GdkEventButton *e,
        gpointer u) {
    (void)w;
    (void)u;
    if (e->type == GDK_BUTTON_PRESS && e->button == 3) {
        snd_mute_toggle();
        g_timeout_add(300, on_poll_once, NULL);
        return TRUE;
    }
    return FALSE;
}

static void on_session_clicked(GtkButton *b, gpointer u) {
    const char *action = (const char *)u;
    char *cmd = g_strdup_printf("cocon-logout %s", action);
    (void)b;
    run_async(cmd);
    g_free(cmd);
    ctrl_hide();
}

/* Hide first: the dropdown is gone before cocon-lock grabs the keyboard
 * (it retries for 1 s anyway). */
static void on_lock_clicked(GtkButton *b, gpointer u) {
    (void)b;
    (void)u;
    ctrl_hide();
    run_async("cocon-lock");
}

static void on_prefs_clicked(GtkButton *b, gpointer u) {
    (void)b;
    (void)u;
    run_async("cocon-prefs");
    ctrl_hide();
}

static gboolean on_win_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w;
    (void)u;
    if (e->keyval == GDK_KEY_Escape) {
        ctrl_hide();
        return TRUE;
    }
    return FALSE;
}

/* The sound selector's menu takes the focus when it opens: checked once
 * the popup is up, so opening it does not hide the panel. */
static gboolean focus_out_hide(gpointer u) {
    (void)u;
    gboolean popup = FALSE;
    if (g_ctl_combo)
        g_object_get(g_ctl_combo, "popup-shown", &popup, NULL);
    if (!popup && !gtk_window_is_active(GTK_WINDOW(g_win)))
        ctrl_hide();
    return G_SOURCE_REMOVE;
}

static gboolean on_win_focus_out(GtkWidget *w, GdkEventFocus *e, gpointer u) {
    (void)w;
    (void)e;
    (void)u;
    DBG("focus-out\n");
    g_idle_add(focus_out_hide, NULL);
    return FALSE;
}

/* One settings row: icon + title/sub stacked left, control right. */
static GtkWidget *setting_row(const char *icon, const char *title,
        GtkWidget **sub_out, GtkWidget **img_out, GtkWidget *control) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *img = gtk_image_new();
    /* normalized content: theme icons have mixed intrinsic padding */
    row_icon_set(GTK_IMAGE(img), icon);
    gtk_widget_set_size_request(img, 36, 36);
    gtk_widget_set_halign(img, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(img, GTK_ALIGN_CENTER);
    if (img_out)
        *img_out = img;
    gtk_box_pack_start(GTK_BOX(row), img, FALSE, FALSE, 0);
    GtkWidget *txt = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *t = gtk_label_new(title);
    gtk_widget_set_halign(t, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(t), "title");
    gtk_box_pack_start(GTK_BOX(txt), t, FALSE, FALSE, 0);
    GtkWidget *sub = gtk_label_new("");
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(sub), "sub");
    gtk_box_pack_start(GTK_BOX(txt), sub, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), txt, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row), control, FALSE, FALSE, 0);
    if (sub_out)
        *sub_out = sub;
    return row;
}

/* Slider row: icon left, "Title  NN%" on one line, the slider right
 * under it out to the right edge. icon is any widget (the sound one is
 * the mixer button), sized like the setting_row icons. */
static GtkWidget *slider_row(GtkWidget *icon, const char *title,
        GtkWidget **val_out, GtkWidget *scale) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(row), icon, FALSE, FALSE, 0);
    GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *t = gtk_label_new(title);
    gtk_style_context_add_class(gtk_widget_get_style_context(t), "title");
    gtk_box_pack_start(GTK_BOX(head), t, FALSE, FALSE, 0);
    GtkWidget *v = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(v), "sub");
    gtk_label_set_ellipsize(GTK_LABEL(v), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(head), v, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(col), head, FALSE, FALSE, 0);
    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
    gtk_box_pack_start(GTK_BOX(col), scale, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), col, TRUE, TRUE, 0);
    *val_out = v;
    return row;
}

static GtkWidget *stat_box(const char *name, GtkWidget **val_out) {
    GtkWidget *f = gtk_frame_new(NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(f), "stat");
    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_container_set_border_width(GTK_CONTAINER(v), 8);
    GtkWidget *n = gtk_label_new(name);
    gtk_style_context_add_class(gtk_widget_get_style_context(n), "statname");
    gtk_box_pack_start(GTK_BOX(v), n, FALSE, FALSE, 0);
    GtkWidget *val = gtk_label_new("—");
    /* long values (ESSID, wired speed) ellipsize instead of widening the
     * panel: the grid is homogeneous, so the widest value counts x3 */
    gtk_label_set_ellipsize(GTK_LABEL(val), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(val), 1);
    gtk_style_context_add_class(gtk_widget_get_style_context(val), "statval");
    gtk_box_pack_start(GTK_BOX(v), val, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(f), v);
    if (val_out)
        *val_out = val;
    return f;
}

static void build_ui(void) {
    g_win = gtk_application_window_new(g_app);
    gtk_window_set_title(GTK_WINDOW(g_win), "Cocon Ctrl");
    gtk_window_set_icon_name(GTK_WINDOW(g_win), "cocon-ctrl");
    gtk_window_set_decorated(GTK_WINDOW(g_win), FALSE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(g_win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(g_win), TRUE);
    gtk_window_set_keep_above(GTK_WINDOW(g_win), TRUE);
    gtk_window_stick(GTK_WINDOW(g_win));
    gtk_window_set_type_hint(GTK_WINDOW(g_win), GDK_WINDOW_TYPE_HINT_NORMAL);
    gtk_window_set_default_size(GTK_WINDOW(g_win), PANEL_W, -1);
    gtk_window_set_resizable(GTK_WINDOW(g_win), FALSE);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        /* Theme colors (SliTaz-Dark / SliTaz-Light define them): the
         * panel follows the dark mode switch live, like its buttons. */
        "#cocon-ctrl { background: @bg_color; }"
        "#cocon-ctrl .title { color: @fg_color; font-size: 14px; }"
        "#cocon-ctrl .sub { color: @insensitive_fg_color; font-size: 11px; }"
        "#cocon-ctrl separator { background: alpha(@fg_color, 0.10); }"
        "#cocon-ctrl .stat { background: alpha(@fg_color, 0.06); border-radius: 10px; }"
        "#cocon-ctrl .statname { color: @insensitive_fg_color; font-size: 11px; }"
        "#cocon-ctrl .statval { color: @fg_color; font-size: 13px; }"
        "#cocon-ctrl button.sess { padding: 8px; }"
        "#cocon-ctrl button.rowbtn { padding: 0; border-width: 0; min-width: 0; min-height: 0; }"
        "#cocon-ctrl button.power { color: @error_color; }"
        /* ALSA control selector: flat, reads like the value next to it */
        "#cocon-ctrl combobox.ctlsel button { background: none; border: none; "
        "box-shadow: none; padding: 0 2px; min-height: 0; "
        "color: @insensitive_fg_color; font-size: 11px; }"
        "#cocon-ctrl combobox.ctlsel arrow { color: @insensitive_fg_color; "
        "min-width: 12px; min-height: 12px; }"
        "#cocon-ctrl combobox.ctlsel button:hover, "
        "#cocon-ctrl combobox.ctlsel button:hover arrow { color: @fg_color; }"
        /* Switches: stock theme slider (16px in a 20px trough) leaves an
         * uneven orange sliver at the knob end when ON. A full-bleed
         * slider + 1px margin gives a deliberate uniform ring instead. */
        "#cocon-ctrl switch { min-width: 46px; min-height: 24px; "
        "border-radius: 12px; padding: 0; border: none; }"
        "#cocon-ctrl switch slider { min-width: 22px; min-height: 22px; "
        "border-radius: 11px; margin: 1px; padding: 0; border: none; }"
        /* ON: substantial knob that fills the trough height (the stock
         * 16px knob looked lost inside the orange trough) + flush right
         * so no orange sliver sticks out past it. OFF knob untouched. */
        "#cocon-ctrl switch:checked slider { min-width: 24px; min-height: 24px; "
        "margin: 0; margin-left: 2px; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gtk_widget_set_name(g_win, "cocon-ctrl");

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 16);
    gtk_container_add(GTK_CONTAINER(g_win), vbox);

    /* Wi-Fi row */
    g_sw_wifi = gtk_switch_new();
    gtk_widget_set_valign(g_sw_wifi, GTK_ALIGN_CENTER);
    GtkWidget *wifi_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *net_btn = gtk_button_new_with_label(_("Networks…"));
    gtk_box_pack_start(GTK_BOX(wifi_box), net_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(wifi_box), g_sw_wifi, FALSE, FALSE, 0);
    g_signal_connect(net_btn, "clicked", G_CALLBACK(on_networks_clicked), NULL);
    g_signal_connect(g_sw_wifi, "notify::active", G_CALLBACK(on_wifi_toggled), NULL);
    g_wifi_row = setting_row("cocon-wifi", _("Wi-Fi"), &g_wifi_sub,
        NULL, wifi_box);
    gtk_box_pack_start(GTK_BOX(vbox), g_wifi_row, FALSE, FALSE, 0);

    /* Bluetooth row: switch + Devices… (trame-gui pairing page) */
    g_sw_bt = gtk_switch_new();
    gtk_widget_set_valign(g_sw_bt, GTK_ALIGN_CENTER);
    GtkWidget *bt_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_bt_dev_btn = gtk_button_new_with_label(_("Devices…"));
    gtk_box_pack_start(GTK_BOX(bt_box), g_bt_dev_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bt_box), g_sw_bt, FALSE, FALSE, 0);
    g_signal_connect(g_bt_dev_btn, "clicked", G_CALLBACK(on_bt_devices_clicked), NULL);
    g_signal_connect(g_sw_bt, "notify::active", G_CALLBACK(on_bt_toggled), NULL);
    g_bt_row = setting_row("cocon-bluetooth", _("Bluetooth"), &g_bt_sub,
        NULL, bt_box);
    gtk_box_pack_start(GTK_BOX(vbox), g_bt_row, FALSE, FALSE, 0);

    /* Dark mode row */
    g_sw_dark = gtk_switch_new();
    gtk_widget_set_valign(g_sw_dark, GTK_ALIGN_CENTER);
    g_signal_connect(g_sw_dark, "notify::active", G_CALLBACK(on_dark_toggled), NULL);
    GtkWidget *dark_row = setting_row("cocon-dark", _("Dark mode"),
        &g_dark_sub, &g_dark_img, g_sw_dark);
    gtk_box_pack_start(GTK_BOX(vbox), dark_row, FALSE, FALSE, 0);
    dark_row_sync(theme_is_dark());
    if (!theme_available()) {
        gtk_widget_set_sensitive(g_sw_dark, FALSE);
        gtk_widget_set_tooltip_text(dark_row, _("Theme not installed"));
    }

    /* Sound row: one speaker icon, which is the mixer button (flat,
     * no padding: same 36px box as the other row icons) */
    g_vol_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    g_signal_connect(g_vol_scale, "value-changed", G_CALLBACK(on_vol_changed), NULL);
    g_mute_btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(g_mute_btn), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_mute_btn),
        "rowbtn");
    GtkWidget *mimg = gtk_image_new();
    row_icon_set(GTK_IMAGE(mimg), "cocon-sound");
    gtk_widget_set_size_request(mimg, 36, 36);
    gtk_container_add(GTK_CONTAINER(g_mute_btn), mimg);
    gtk_widget_set_tooltip_text(g_mute_btn, _("Open mixer (right-click: mute)"));
    g_signal_connect(g_mute_btn, "clicked", G_CALLBACK(on_mixer_clicked), NULL);
    g_signal_connect(g_mute_btn, "button-press-event",
        G_CALLBACK(on_mixer_button_press), NULL);
    gtk_box_pack_start(GTK_BOX(vbox),
        slider_row(g_mute_btn, _("Sound"), &g_vol_label, g_vol_scale),
        FALSE, FALSE, 0);
    /* ALSA control selector, flat, after the volume value: hidden until
     * snd_ctl_sync() finds a card with several playback volumes */
    g_ctl_combo = gtk_combo_box_text_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(g_ctl_combo),
        "ctlsel");
    gtk_widget_set_tooltip_text(g_ctl_combo, _("Mixer control driven by the slider"));
    gtk_widget_set_valign(g_ctl_combo, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(gtk_widget_get_parent(g_vol_label)), g_ctl_combo,
        FALSE, FALSE, 0);
    show_if(g_ctl_combo, FALSE);
    g_signal_connect(g_ctl_combo, "changed", G_CALLBACK(on_ctl_changed), NULL);

    /* Brightness row: same layout as sound */
    g_bl_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 5, 100, 1);
    g_signal_connect(g_bl_scale, "value-changed", G_CALLBACK(on_bl_changed), NULL);
    GtkWidget *bimg = gtk_image_new();
    row_icon_set(GTK_IMAGE(bimg), "cocon-brightness");
    gtk_widget_set_size_request(bimg, 36, 36);
    g_bl_row = slider_row(bimg, _("Brightness"), &g_bl_label, g_bl_scale);
    gtk_box_pack_start(GTK_BOX(vbox), g_bl_row, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),
        FALSE, FALSE, 2);

    /* Stats */
    GtkWidget *stats = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(stats), 8);
    gtk_grid_set_column_homogeneous(GTK_GRID(stats), TRUE);
    g_box_bat = stat_box(_("Battery"), &g_st_bat);
    gtk_grid_attach(GTK_GRID(stats), g_box_bat, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(stats), stat_box(_("Network"), &g_st_net), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(stats), stat_box(_("Memory"), &g_st_mem), 2, 0, 1, 1);
    gtk_box_pack_start(GTK_BOX(vbox), stats, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL),
        FALSE, FALSE, 2);

    /* Apps row: the desktop preferences gear (square) when cocon-prefs
     * is installed, above the lock square, then Packages / System /
     * Monitor, each only if installed */
    GtkWidget *arow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *apps = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(apps), TRUE);
    char *prefs = g_find_program_in_path("cocon-prefs");
    if (prefs) {
        /* its own icon, like the app buttons beside it */
        GtkWidget *g = gtk_button_new_from_icon_name(
            gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), "cocon-prefs")
            ? "cocon-prefs" : "emblem-system-symbolic", GTK_ICON_SIZE_BUTTON);
        gtk_widget_set_tooltip_text(g, _("Desktop Preferences"));
        gtk_style_context_add_class(gtk_widget_get_style_context(g), "sess");
        g_signal_connect(g, "clicked", G_CALLBACK(on_prefs_clicked), NULL);
        gtk_box_pack_start(GTK_BOX(arow), g, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(arow), apps, TRUE, TRUE, 0);
    GtkWidget *pkg_btn = app_button("spk-gui.desktop", _("Packages"));
    GtkWidget *sys_btn = app_button("trame-gui.desktop", _("System"));
    GtkWidget *mon_btn = app_button("cocon-mon.desktop", _("Monitor"));
    if (pkg_btn)
        gtk_box_pack_start(GTK_BOX(apps), pkg_btn, TRUE, TRUE, 0);
    if (sys_btn)
        gtk_box_pack_start(GTK_BOX(apps), sys_btn, TRUE, TRUE, 0);
    if (mon_btn)
        gtk_box_pack_start(GTK_BOX(apps), mon_btn, TRUE, TRUE, 0);
    if (pkg_btn || sys_btn || mon_btn || prefs)
        gtk_box_pack_start(GTK_BOX(vbox), arow, FALSE, FALSE, 0);
    else
        gtk_widget_destroy(arow);
    g_free(prefs);

    /* Session row: the lock square (when cocon-lock is installed), then
     * Log Out / Restart / Shut Down, same layout as the apps row */
    GtkWidget *srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    char *lock = g_find_program_in_path("cocon-lock");
    if (lock) {
        GtkWidget *l = gtk_button_new_from_icon_name(
            gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), "cocon-lock")
            ? "cocon-lock" : "system-lock-screen-symbolic", GTK_ICON_SIZE_BUTTON);
        gtk_widget_set_tooltip_text(l, _("Lock Screen"));
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "sess");
        g_signal_connect(l, "clicked", G_CALLBACK(on_lock_clicked), NULL);
        gtk_box_pack_start(GTK_BOX(srow), l, FALSE, FALSE, 0);
    }
    g_free(lock);
    GtkWidget *sess = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(sess), TRUE);
    gtk_box_pack_start(GTK_BOX(srow), sess, TRUE, TRUE, 0);
    struct {
        const char *label;
        const char *icon;
        const char *action;
        gboolean danger;
    } buttons[] = {
        { N_("Log Out"), "system-log-out", "exit", FALSE },
        { N_("Restart"), "system-reboot", "reboot", FALSE },
        { N_("Shut Down"), "system-shutdown", "halt", TRUE },
    };
    for (unsigned i = 0; i < 3; i++) {
        GtkWidget *b = gtk_button_new_with_label(_(buttons[i].label));
        GtkWidget *bi = gtk_image_new_from_icon_name(buttons[i].icon,
            GTK_ICON_SIZE_BUTTON);
        gtk_button_set_image(GTK_BUTTON(b), bi);
        gtk_style_context_add_class(gtk_widget_get_style_context(b), "sess");
        if (buttons[i].danger)
            gtk_style_context_add_class(gtk_widget_get_style_context(b), "power");
        g_signal_connect(b, "clicked", G_CALLBACK(on_session_clicked),
            (gpointer)buttons[i].action);
        gtk_box_pack_start(GTK_BOX(sess), b, TRUE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(vbox), srow, FALSE, FALSE, 0);

    g_signal_connect(g_win, "key-press-event", G_CALLBACK(on_win_key), NULL);
    g_signal_connect(g_win, "focus-out-event", G_CALLBACK(on_win_focus_out), NULL);
}

/* ---------- Ctrl+Super observer (XRecord observer thread, no grab) ----------
 * XRecord only *watches* the key stream: nothing is grabbed, so Openbox
 * keeps every Ctrl+Super+key binding. A lone press/release of Super toggles. */

typedef struct {
    int kc_l, kc_r;
} HkKeys;

static void hk_record_cb(XPointer priv, XRecordInterceptData *d) {
    HkKeys *k = (HkKeys *)priv;
    if (d->category == XRecordFromServer && d->data) {
        const xEvent *ev = (const xEvent *)d->data;
        int type = ev->u.u.type & 0x7f;
        int kc = ev->u.u.detail;
        unsigned state = ev->u.keyButtonPointer.state;
        gboolean is_super = (kc == k->kc_l || kc == k->kc_r);
        if (type == KeyPress) {
            if (is_super && (state & ControlMask)) {
                DBG("armed\n");
                g_combo_armed = TRUE;
                g_other_key = FALSE;
            } else if (g_combo_armed) {
                g_other_key = TRUE; /* Super + another key: not a toggle */
            }
        } else if (type == KeyRelease) {
            if (is_super && g_combo_armed) {
                g_combo_armed = FALSE;
                if (!g_other_key)
                    g_main_context_invoke(NULL, toggle_in_main, NULL);
                g_other_key = FALSE;
            }
        }
    }
    XRecordFreeData(d);
}

static void *combo_thread(void *unused) {
    (void)unused;
    static HkKeys keys;
    Display *ctl = XOpenDisplay(NULL);
    Display *data = XOpenDisplay(NULL);
    int major, minor;
    if (!ctl || !data || !XRecordQueryVersion(ctl, &major, &minor)) {
        g_warning("cocon-ctrl: XRecord extension unavailable, no Ctrl+Super hotkey");
        return NULL;
    }
    XSynchronize(ctl, True);
    keys.kc_l = XKeysymToKeycode(ctl, XK_Super_L);
    keys.kc_r = XKeysymToKeycode(ctl, XK_Super_R);
    XRecordRange *range = XRecordAllocRange();
    range->device_events.first = KeyPress;
    range->device_events.last = KeyRelease;
    XRecordClientSpec spec = XRecordAllClients;
    XRecordContext rc = XRecordCreateContext(ctl, 0, &spec, 1, &range, 1);
    XFree(range);
    if (!rc || !XRecordEnableContext(data, rc, hk_record_cb, (XPointer)&keys))
        g_warning("cocon-ctrl: XRecord context failed, no Ctrl+Super hotkey");
    /* only reached on failure: EnableContext blocks while recording */
    XCloseDisplay(data);
    XCloseDisplay(ctl);
    return NULL;
}

/* ---------- test probe: states without touching the system ---------- */

static void debug_dump(void) {
    if (!getenv("COCON_CTRL_DEBUG"))
        return;
    WifiInfo w = wifi_info();
    char rif[32] = "";
    net_default_iface(rif, sizeof rif);
    g_printerr("cocon-ctrl-debug: wifi present=%d iface='%s' up=%d essid='%s' "
        "qual=%d/%d route='%s'\n", w.present, w.iface, w.up, w.essid,
        w.qual, w.qual_max, rif);
    BtInfo bi = bt_info();
    g_printerr("cocon-ctrl-debug: bt present=%d usable=%d on=%d addr='%s'\n",
        bi.present, bi.usable, bi.on, bi.addr);
    BlInfo l = bl_info();
    g_printerr("cocon-ctrl-debug: backlight present=%d dev='%s' pct=%d\n",
        l.present, l.dev, l.pct);
    SndInfo s = snd_info();
    g_printerr("cocon-ctrl-debug: snd ok=%d sink='%s' vol=%d mute=%d\n",
        s.ok, s.sink, s.vol, s.mute);
    if (g_snd_alsa && s.ok) {
        char **ctls = snd_alsa_controls();
        char *j = ctls ? g_strjoinv(",", ctls) : g_strdup("");
        g_printerr("cocon-ctrl-debug: alsa card=%d ctl='%s' pref='%s' "
            "controls='%s'\n", g_alsa_card, g_alsa_ctl, g_alsa_pref, j);
        g_free(j);
        g_strfreev(ctls);
    }
    BatInfo b = bat_info();
    g_printerr("cocon-ctrl-debug: bat present=%d pct=%d status='%s'\n",
        b.present, b.pct, b.status);
    g_printerr("cocon-ctrl-debug: theme dark=%d available=%d\n",
        theme_is_dark(), theme_available());
}

/* ---------- application ---------- */

static void on_activate(GApplication *app, gpointer u) {
    (void)app;
    (void)u;
    if (g_daemon && g_win && !gtk_widget_is_visible(g_win))
        return; /* daemon: stay hidden until Ctrl+Super */
    ctrl_toggle();
}

static void on_startup(GApplication *app, gpointer u) {
    (void)app;
    (void)u;
    g_unsetenv("GDK_GL");   /* read by gtk_init, not for launched apps */
    build_ui();
    refresh_stats();
    debug_dump();
    /* staging test: COCON_CTRL_TEST_THEME=dark|light applies the theme
     * (honors $HOME, so HOME=/tmp/stage keeps the real home untouched). */
    const char *tt = getenv("COCON_CTRL_TEST_THEME");
    if (tt && (!strcmp(tt, "dark") || !strcmp(tt, "light")))
        theme_apply(!strcmp(tt, "dark"));
    g_timeout_add_seconds(POLL_S, on_poll, NULL);
    if (g_daemon) {
        pthread_t th;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_create(&th, &at, combo_thread, NULL);
        pthread_attr_destroy(&at);
        g_application_hold(G_APPLICATION(g_app)); /* stay alive while hidden */
        on_bat_check(NULL);
        g_timeout_add_seconds(BAT_CHECK_S, on_bat_check, NULL);
    }
}

static gint on_cmdline(GApplication *app, GApplicationCommandLine *cl, gpointer u) {
    (void)u;
    int argc;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    gboolean do_toggle = FALSE, do_show = FALSE, do_hide = FALSE, do_quit = FALSE;
    int theme = -1;
    char *accent = NULL;
    for (int i = 1; i < argc; i++) {
        /* --accent #rrggbb|default: cocon-prefs (Appearance) */
        if (!strcmp(argv[i], "--accent") && i + 1 < argc) {
            g_free(accent);
            accent = g_strdup(argv[++i]);
            continue;
        }
        /* --theme dark|light: cocon-prefs (Appearance) uses this mode */
        if (!strcmp(argv[i], "--theme") && i + 1 < argc) {
            theme = !strcmp(argv[++i], "dark");
            continue;
        }
        if (!strcmp(argv[i], "--toggle"))
            do_toggle = TRUE;
        else if (!strcmp(argv[i], "--show"))
            do_show = TRUE;
        else if (!strcmp(argv[i], "--hide"))
            do_hide = TRUE;
        else if (!strcmp(argv[i], "--quit") || !strcmp(argv[i], "-q"))
            do_quit = TRUE;
        else if (!strcmp(argv[i], "--daemon"))
            g_daemon = TRUE;
    }
    g_strfreev(argv);
    if (do_quit) {
        g_free(accent);
        g_application_quit(app);
        return 0;
    }
    if (accent) {
        accent_save(strcmp(accent, "default") ? accent : ACCENT_DEF);
        g_free(accent);
        if (theme < 0)
            theme = theme_is_dark();
    }
    if (theme >= 0) {
        theme_apply(theme);
        dark_row_sync(theme);
        if (g_sw_dark) {
            g_syncing = TRUE;
            gtk_switch_set_active(GTK_SWITCH(g_sw_dark), theme);
            g_syncing = FALSE;
        }
        return 0;
    }
    if (do_hide)
        ctrl_hide();
    else if (do_show)
        ctrl_show();
    else if (do_toggle)
        ctrl_toggle();
    else
        g_application_activate(app);
    return 0;
}

int main(int argc, char **argv) {
    /* No accessibility bus on SliTaz: cut the atk bridge before GTK init. */
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    /* GTK 3 loads libGL and the Mesa driver when it opens the display,
     * only to pick visuals: about 2.5 MiB per process, and we never draw
     * with GL. Dropped again at startup, so launched apps keep GL. */
    g_setenv("GDK_GL", "disable", TRUE);
    /* Bound trame status queries (bluetoothctl under the hood): the 2 s
     * GUI poll must never block long on a hung bluetoothd. */
    g_setenv("BT_TIMEOUT", "2", TRUE);
    /* i18n: source strings are English, translations ship as .mo (see po/). */
    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--daemon"))
            g_daemon = TRUE;
    snd_conf_load();

    g_app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g_app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(g_app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(g_app, "command-line", G_CALLBACK(on_cmdline), NULL);
    int st = g_application_run(G_APPLICATION(g_app), argc, argv);
    g_object_unref(g_app);
    return st;
}
