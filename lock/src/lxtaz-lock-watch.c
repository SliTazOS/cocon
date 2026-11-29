/*
 * lxtaz-lock-watch - session watcher for lxtaz-lock: turns the screen
 * off and locks the session after some idle time.
 *
 * Reads ~/.config/lxtaz/lock.conf (else /etc/xdg/lxtaz/lock.conf, else
 * built-in defaults) and applies it to the X server: DPMS for the screen
 * off delay, the X screen saver timer for the lock delay. The lock itself
 * starts on the screen saver's own ScreenSaverNotify event: no polling.
 * The file is followed with inotify, so a change from lxtaz-prefs (or a
 * text editor) applies at once. One watcher per display.
 *
 * Not setuid: it only runs lxtaz-lock, which is.
 *
 * Usage: lxtaz-lock-watch [--help]
 *   LXTAZ_LOCK_DEBUG=1 prints what it applies and sees.
 *
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */

#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/extensions/dpms.h>
#include <X11/extensions/scrnsaver.h>

#define CONF_NAME "lock.conf"

/* Built-in defaults: the screen turns off and the session locks together */
#define DEF_SCREEN_OFF 10
#define DEF_LOCK_IDLE  10

static struct {
    int screen_off;     /* minutes, 0 = never */
    int lock_idle;      /* minutes, 0 = never */
} conf;

static Display *dpy;
static int ss_event = -1;
static int has_dpms;
static char conf_dir[PATH_MAX];
static volatile sig_atomic_t lock_pid;
static int debug;

#define DBG(...) do { if (debug) fprintf(stderr, "lxtaz-lock-watch: " __VA_ARGS__); } while (0)

static void on_child(int sig) {
    (void)sig;
    int saved = errno;
    pid_t p;
    while ((p = waitpid(-1, NULL, WNOHANG)) > 0)
        if (p == lock_pid)
            lock_pid = 0;
    errno = saved;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t')
        s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' ||
                     e[-1] == '\r'))
        *--e = '\0';
    return s;
}

static int minutes(const char *v, int def) {
    char *end;
    long n = strtol(v, &end, 10);
    if (end == v || n < 0 || n > 1440)
        return def;
    return (int)n;
}

/* Small INI reader: [screen] off=N, [lock] idle=N. Unknown keys and
 * sections are left alone (prefs keeps them, other tools may add some). */
static int read_conf(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[256], sect[32] = "";
    while (fgets(line, sizeof line, f)) {
        char *l = trim(line);
        if (!*l || *l == '#' || *l == ';')
            continue;
        if (*l == '[') {
            char *e = strchr(l, ']');
            if (e) {
                *e = '\0';
                snprintf(sect, sizeof sect, "%s", l + 1);
            }
            continue;
        }
        char *eq = strchr(l, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *k = trim(l), *v = trim(eq + 1);
        if (!strcmp(sect, "screen") && !strcmp(k, "off"))
            conf.screen_off = minutes(v, DEF_SCREEN_OFF);
        else if (!strcmp(sect, "lock") && !strcmp(k, "idle"))
            conf.lock_idle = minutes(v, DEF_LOCK_IDLE);
    }
    fclose(f);
    return 1;
}

static void load_conf(void) {
    conf.screen_off = DEF_SCREEN_OFF;
    conf.lock_idle = DEF_LOCK_IDLE;
    char path[PATH_MAX + 16];
    snprintf(path, sizeof path, "%s/" CONF_NAME, conf_dir);
    if (!read_conf(path))
        read_conf("/etc/xdg/lxtaz/" CONF_NAME);
}

/* Screen off: DPMS standby = suspend = off, most screens only know off.
 * Lock: the X screen saver timer, which sends ScreenSaverNotify. Without
 * an idle lock the timer is off, so X never blanks on its own: the
 * screen off delay is DPMS only. */
static void apply(void) {
    int off = conf.screen_off * 60, idle = conf.lock_idle * 60;
    XSetScreenSaver(dpy, idle, 0, PreferBlanking, DefaultExposures);
    if (has_dpms) {
        if (off > 0) {
            DPMSSetTimeouts(dpy, off, off, off);
            DPMSEnable(dpy);
        } else {
            DPMSDisable(dpy);
        }
    }
    XFlush(dpy);
    DBG("screen off %d min, lock after %d min\n", conf.screen_off,
        conf.lock_idle);
}

static void run_lock(void) {
    if (lock_pid) {
        DBG("already locked (pid %d)\n", (int)lock_pid);
        return;
    }
    pid_t p = fork();
    if (p == 0) {
        close(ConnectionNumber(dpy));
        execlp("lxtaz-lock", "lxtaz-lock", NULL);
        fprintf(stderr, "lxtaz-lock-watch: cannot run lxtaz-lock\n");
        _exit(127);
    }
    if (p > 0)
        lock_pid = p;
    DBG("idle: lxtaz-lock started (pid %d)\n", (int)p);
}

/* One watcher per display: owner of the _LXTAZ_LOCK_WATCH selection. */
static int claim_display(void) {
    Atom sel = XInternAtom(dpy, "_LXTAZ_LOCK_WATCH", False);
    if (XGetSelectionOwner(dpy, sel) != None)
        return 0;
    Window w = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, 1, 1,
                                   0, 0, 0);
    XSetSelectionOwner(dpy, sel, w, CurrentTime);
    return XGetSelectionOwner(dpy, sel) == w;
}

static int watch_conf(void) {
    mkdir(conf_dir, 0755);      /* ~/.config/lxtaz, if not there yet */
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0)
        return -1;
    if (inotify_add_watch(fd, conf_dir, IN_CLOSE_WRITE | IN_MOVED_TO |
                          IN_DELETE | IN_MOVED_FROM) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* TRUE when lock.conf is among the inotify events read */
static int conf_changed(int fd) {
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    int hit = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        for (char *p = buf; p < buf + n;) {
            struct inotify_event *e = (struct inotify_event *)p;
            if (e->len && !strcmp(e->name, CONF_NAME))
                hit = 1;
            p += sizeof *e + e->len;
        }
    }
    return hit;
}

int main(int argc, char **argv) {
    if (argc > 1) {
        printf("Usage: lxtaz-lock-watch\n"
               "Turn the screen off and lock the X session after some idle\n"
               "time, as set in ~/.config/lxtaz/lock.conf:\n"
               "  [screen] off=MINUTES   [lock] idle=MINUTES   (0 = never)\n");
        return strcmp(argv[1], "--help") && strcmp(argv[1], "-h");
    }
    debug = getenv("LXTAZ_LOCK_DEBUG") != NULL;

    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg)
        snprintf(conf_dir, sizeof conf_dir, "%s/lxtaz", xdg);
    else if (home)
        snprintf(conf_dir, sizeof conf_dir, "%s/.config/lxtaz", home);
    else
        return 1;

    dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "lxtaz-lock-watch: cannot open display\n");
        return 1;
    }
    if (!claim_display()) {
        DBG("another watcher runs on this display\n");
        return 0;
    }
    int ss_err, dummy;
    if (!XScreenSaverQueryExtension(dpy, &ss_event, &ss_err)) {
        fprintf(stderr, "lxtaz-lock-watch: no MIT-SCREEN-SAVER extension\n");
        return 1;
    }
    has_dpms = DPMSQueryExtension(dpy, &dummy, &dummy) && DPMSCapable(dpy);
    for (int s = 0; s < ScreenCount(dpy); s++)
        XScreenSaverSelectInput(dpy, RootWindow(dpy, s), ScreenSaverNotifyMask);

    struct sigaction sa = {0};
    sa.sa_handler = on_child;
    sa.sa_flags = SA_NOCLDSTOP;     /* no SA_RESTART: poll() wakes up */
    sigaction(SIGCHLD, &sa, NULL);

    load_conf();
    apply();
    int ifd = watch_conf();

    struct pollfd pfd[2] = {
        { ConnectionNumber(dpy), POLLIN, 0 },
        { ifd, POLLIN, 0 },
    };
    for (;;) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == ss_event + ScreenSaverNotify) {
                XScreenSaverNotifyEvent *se = (XScreenSaverNotifyEvent *)&ev;
                DBG("screen saver %s\n", se->state == ScreenSaverOn ? "on" :
                    se->state == ScreenSaverOff ? "off" : "cycle");
                if (se->state == ScreenSaverOn && conf.lock_idle > 0)
                    run_lock();
            }
        }
        if (poll(pfd, ifd >= 0 ? 2 : 1, -1) < 0 && errno != EINTR)
            break;
        if (ifd >= 0 && (pfd[1].revents & POLLIN) && conf_changed(ifd)) {
            load_conf();
            apply();
        }
        if (pfd[0].revents & (POLLHUP | POLLERR))
            break;
    }
    return 0;
}
