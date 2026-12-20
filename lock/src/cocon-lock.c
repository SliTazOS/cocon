/*
 * cocon-lock - lock the X session: black screen and a password field.
 *
 * The session stays open with its windows; the user types their own
 * password and finds everything as it was. Setuid root only to read the
 * caller's hash in /etc/shadow (SliTaz has no PAM): the hash is copied,
 * then root is dropped for good BEFORE locale, X or fonts are touched.
 * Plain Xlib + Xft, no GTK (GTK refuses to run setuid, and one process
 * means one way to crash, not two).
 *
 * Keyboard and pointer are grabbed, every X screen is covered, and the
 * lock raises itself over any window mapped later. By design a process
 * of the same user can still kill it, and VT switching stays open: see
 * README.md.
 *
 * Usage: cocon-lock [COMMAND [ARG...]]
 *   COMMAND runs once the screen is locked (e.g. a suspend).
 *   Exit 0 when unlocked, 1 when the screen could not be locked.
 *
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */

#define _GNU_SOURCE
#include <crypt.h>
#include <ctype.h>
#include <fcntl.h>
#include <grp.h>
#include <libintl.h>
#include <locale.h>
#include <poll.h>
#include <pwd.h>
#include <shadow.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/Xft/Xft.h>
#include <X11/extensions/Xrandr.h>

#ifndef GETTEXT_PACKAGE
#define GETTEXT_PACKAGE "cocon-lock"
#endif
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif
#define _(s) gettext(s)

#define PASS_MAX   256
#define IDLE_HIDE  30   /* s without input before the prompt goes away */
#define DELAY_MAX  30   /* s, longest wait after wrong passwords */

#define COL_BG     "#000000"
#define COL_FIELD  "#15171b"
#define COL_FG     "#e6e8ed"
#define COL_DIM    "#7d828c"
#define COL_ACCENT "#fcaf3e"
#define COL_ERROR  "#e5534b"

enum { E_NONE, E_NOUSER, E_NOHASH, E_LOCKED };
enum { C_BG, C_FIELD, C_FG, C_DIM, C_ACCENT, C_ERROR, C_N };

static char *hash;              /* copy of the caller's hash */
static char who[128];           /* name shown on the lock */
static char live_pass[64];      /* live system, password = login: shown */

static Display *dpy;
static int nscr;
static Window *wins;
static Window w0;               /* default screen's window, holds the grab */
static int scr0;
static XftFont *font_big, *font_small;
static XftColor col[C_N];
static XIC xic;
static int mon_x, mon_y, mon_w, mon_h;  /* monitor the prompt sits on */
static int rr_event = -1;

static char pass[PASS_MAX];
static int plen;
static int fails;
static time_t wait_until;       /* keys ignored until then */
static time_t last_input;
static int hidden, checking, wrong, caps;

static void die(const char *fmt, ...) {
    va_list ap;
    fputs("cocon-lock: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

/* memset that the compiler cannot drop (no explicit_bzero in glibc 2.20) */
static void wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--)
        *v++ = 0;
}

/* Live system: / is the initramfs (rootfs or tmpfs), as in cocon-welcome */
static int is_live(void) {
    FILE *f = fopen("/proc/mounts", "r");
    char line[512], dev[256], mnt[256], type[64];
    int live = 0;
    if (!f)
        return 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%255s %255s %63s", dev, mnt, type) == 3 && !strcmp(mnt, "/"))
            live = !strcmp(type, "rootfs") || !strcmp(type, "tmpfs");
    fclose(f);
    return live;
}

/* Runs as root (setuid): touches nothing but passwd/shadow. */
static int read_hash(void) {
    struct passwd *pw = getpwuid(getuid());
    if (!pw)
        return E_NOUSER;
    size_t n = strcspn(pw->pw_gecos ? pw->pw_gecos : "", ",");
    /* "Full Name (login)", or the login alone */
    if (n && n < 64 && (strncmp(pw->pw_gecos, pw->pw_name, n) ||
                        pw->pw_name[n]))
        snprintf(who, sizeof who, "%.*s (%.32s)", (int)n, pw->pw_gecos,
                 pw->pw_name);
    else
        snprintf(who, sizeof who, "%s", pw->pw_name);
#ifdef LOCK_TEST
    /* make test: fixed password "test", no setuid needed */
    const char *h = crypt("test", "$6$coconlocktest$");
#else
    const char *h = pw->pw_passwd;
    struct spwd *sp = getspnam(pw->pw_name);
    if (sp)
        h = sp->sp_pwdp;
#endif
    if (!h || !strcmp(h, "x"))
        return E_NOHASH;
    /* a locked account would never unlock: refuse to lock at all */
    if (h[0] == '!' || h[0] == '*')
        return E_LOCKED;
    hash = strdup(h);
    /* bootopts.sh sets login:login on a live system: say it, while true */
    if (hash && is_live()) {
        char *c = crypt(pw->pw_name, hash);
        if (c && !strcmp(c, hash))
            snprintf(live_pass, sizeof live_pass, "%s", pw->pw_name);
    }
#ifndef LOCK_TEST
    if (sp)
        wipe(sp->sp_pwdp, strlen(sp->sp_pwdp));
    endspent();
#endif
    endpwent();
    return hash ? E_NONE : E_NOHASH;
}

static void drop_root(void) {
    uid_t uid = getuid();
    gid_t gid = getgid();
    if (geteuid() == 0 && uid != 0 && setgroups(0, NULL) < 0)
        die("setgroups failed");
    if (setgid(gid) < 0 || setuid(uid) < 0)
        die("cannot drop privileges");
    if (uid != 0 && (setuid(0) != -1 || seteuid(0) != -1))
        die("root privileges still there, refusing to run");
}

/* The kernel OOM killer must not unlock the screen: needs root. */
static void oom_protect(void) {
    int fd = open("/proc/self/oom_score_adj", O_WRONLY);
    if (fd < 0)
        return;
    if (write(fd, "-1000\n", 6) < 0) {
        /* not setuid (make test): nothing to do */
    }
    close(fd);
}

/* ---- display ---------------------------------------------------- */

/* The accent of the theme: cocon-ctrl saves the user's choice in
 * ctrl.conf ([theme] accent=#rrggbb), the SliTaz orange otherwise. Read
 * after drop_root(), as the user. A dark accent is drawn half way to
 * white: it is a thin border and a line of text on black. */
static void accent_read(char *out) {
    strcpy(out, COL_ACCENT);
    struct passwd *pw = getpwuid(getuid());
    if (!pw || !pw->pw_dir)
        return;
    char path[512], line[128];
    snprintf(path, sizeof path, "%s/.config/cocon/ctrl.conf", pw->pw_dir);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    int in_theme = 0;
    unsigned r, g, b;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[')
            in_theme = !strcmp(line, "[theme]");
        else if (in_theme && !strncmp(line, "accent=#", 8) && strlen(line) == 14
                 && strspn(line + 8, "0123456789abcdefABCDEF") == 6
                 && sscanf(line + 8, "%2x%2x%2x", &r, &g, &b) == 3) {
            if ((r * 299 + g * 587 + b * 114) / 1000 < 120) {
                r = (r + 255) / 2;
                g = (g + 255) / 2;
                b = (b + 255) / 2;
            }
            snprintf(out, 8, "#%02x%02x%02x", r, g, b);
        }
    }
    fclose(f);
}

/* RandR 1.2/1.3 servers (the NVIDIA driver): the CRTC of the primary
 * output, else the first CRTC in use. */
static int find_crtc(Window root) {
    XRRScreenResources *res = XRRGetScreenResourcesCurrent(dpy, root);
    if (!res)
        return 0;
    RROutput prim = XRRGetOutputPrimary(dpy, root);
    int found = 0;
    for (int pass = 0; pass < 2 && !found; pass++) {
        for (int i = 0; i < res->noutput && !found; i++) {
            if (pass == 0 && res->outputs[i] != prim)
                continue;
            XRROutputInfo *o = XRRGetOutputInfo(dpy, res, res->outputs[i]);
            if (o && o->connection == RR_Connected && o->crtc) {
                XRRCrtcInfo *c = XRRGetCrtcInfo(dpy, res, o->crtc);
                if (c && c->width && c->height) {
                    mon_x = c->x;
                    mon_y = c->y;
                    mon_w = c->width;
                    mon_h = c->height;
                    found = 1;
                }
                if (c)
                    XRRFreeCrtcInfo(c);
            }
            if (o)
                XRRFreeOutputInfo(o);
        }
    }
    XRRFreeScreenResources(res);
    return found;
}

/* The prompt goes on the primary monitor: RandR 1.5 monitors, else the
 * primary output's CRTC (RandR 1.2+), else the whole X screen. */
static void find_monitor(void) {
    Screen *s = ScreenOfDisplay(dpy, scr0);
    Window root = RootWindow(dpy, scr0);
    mon_x = 0;
    mon_y = 0;
    mon_w = WidthOfScreen(s);
    mon_h = HeightOfScreen(s);
    int maj = 0, min = 0;
    if (rr_event < 0 || !XRRQueryVersion(dpy, &maj, &min))
        return;
    if (maj * 100 + min < 105) {
        if (maj * 100 + min >= 102)
            find_crtc(root);
        return;
    }
    int n = 0;
    XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);
    if (!m)
        return;
    int pick = -1;
    for (int i = 0; i < n; i++)
        if (m[i].primary)
            pick = i;
    if (pick < 0 && n > 0)
        pick = 0;
    if (pick >= 0) {
        mon_x = m[pick].x;
        mon_y = m[pick].y;
        mon_w = m[pick].width;
        mon_h = m[pick].height;
    }
    XRRFreeMonitors(m);
}

static int text_width(XftFont *f, const char *s) {
    XGlyphInfo gi;
    XftTextExtentsUtf8(dpy, f, (const FcChar8 *)s, strlen(s), &gi);
    return gi.xOff;
}

static void draw_text(XftDraw *d, XftFont *f, XftColor *c, int cx, int y,
                      const char *s) {
    int x = cx - text_width(f, s) / 2;
    XftDrawStringUtf8(d, c, f, x, y + f->ascent, (const FcChar8 *)s,
                      strlen(s));
}

static int utf8_len(const char *s, int n) {
    int c = 0;
    for (int i = 0; i < n; i++)
        if ((s[i] & 0xc0) != 0x80)
            c++;
    return c;
}

static void draw(void) {
    int bh = font_big->ascent + font_big->descent;
    int sh = font_small->ascent + font_small->descent;
    int fw = bh * 12, fh = sh * 2 + 8, gap = sh;
    /* two message lines: a wrong password typed with Caps Lock on */
    int W = fw + 2 * bh * 4, H = bh + gap + fh + gap / 2 + 2 * sh + 4;
    if (W > mon_w)
        W = mon_w;
    if (fw > W)
        fw = W;
    int depth = DefaultDepth(dpy, scr0);
    Pixmap pm = XCreatePixmap(dpy, w0, W, H, depth);
    XftDraw *d = XftDrawCreate(dpy, pm, DefaultVisual(dpy, scr0),
                               DefaultColormap(dpy, scr0));
    XftDrawRect(d, &col[C_BG], 0, 0, W, H);

    if (!hidden) {
        int cx = W / 2;
        draw_text(d, font_big, &col[C_FG], cx, 0, who);

        int fx = (W - fw) / 2, fy = bh + gap;
        XftColor *border = wrong ? &col[C_ERROR] :
                           plen ? &col[C_ACCENT] : &col[C_DIM];
        XftDrawRect(d, border, fx, fy, fw, fh);
        XftDrawRect(d, &col[C_FIELD], fx + 1, fy + 1, fw - 2, fh - 2);

        int ty = fy + (fh - sh) / 2;
        if (!plen) {
            draw_text(d, font_small, &col[C_DIM], cx, ty, _("Password"));
        } else {
            /* one dot per character, as many as fit */
            int dot = text_width(font_small, "\xe2\x97\x8f");
            int n = utf8_len(pass, plen), max = (fw - sh) / (dot ? dot : 1);
            char dots[PASS_MAX * 3 + 1];
            int k = 0;
            for (int i = 0; i < n && i < max && i < PASS_MAX; i++) {
                memcpy(dots + k, "\xe2\x97\x8f", 3);
                k += 3;
            }
            dots[k] = '\0';
            draw_text(d, font_small, &col[C_FG], cx, ty, dots);
        }

        char msg[160] = "";
        XftColor *mc = &col[C_DIM];
        time_t now = time(NULL);
        if (checking) {
            snprintf(msg, sizeof msg, "%s", _("Checking..."));
        } else if (wrong && now < wait_until) {
            snprintf(msg, sizeof msg, _("Wrong password, wait %d s"),
                     (int)(wait_until - now));
            mc = &col[C_ERROR];
        } else if (wrong) {
            snprintf(msg, sizeof msg, "%s", _("Wrong password"));
            mc = &col[C_ERROR];
        } else if (caps) {
            snprintf(msg, sizeof msg, "%s", _("Caps Lock is on"));
            mc = &col[C_ACCENT];
        } else if (*live_pass) {
            snprintf(msg, sizeof msg, _("Live system: the password is %s"), live_pass);
        }
        if (*msg)
            draw_text(d, font_small, mc, cx, fy + fh + gap / 2, msg);
        /* the likely reason the password was wrong: shown under it */
        if (caps && mc == &col[C_ERROR])
            draw_text(d, font_small, &col[C_ACCENT], cx,
                      fy + fh + gap / 2 + sh + 4, _("Caps Lock is on"));
    }

    int x = mon_x + (mon_w - W) / 2, y = mon_y + (mon_h - H) / 2;
    GC gc = XCreateGC(dpy, pm, 0, NULL);
    XCopyArea(dpy, pm, w0, gc, 0, 0, W, H, x, y);
    XFreeGC(dpy, gc);
    XftDrawDestroy(d);
    XFreePixmap(dpy, pm);
    XFlush(dpy);
}

static void update_caps(void) {
    unsigned int st = 0;
    if (XkbGetIndicatorState(dpy, XkbUseCoreKbd, &st) == Success)
        caps = st & 1;
}

static void lock_screens(void) {
    nscr = ScreenCount(dpy);
    scr0 = DefaultScreen(dpy);
    wins = calloc(nscr, sizeof *wins);
    if (!wins)
        die("out of memory");
    for (int s = 0; s < nscr; s++) {
        Window root = RootWindow(dpy, s);
        XSetWindowAttributes wa = {0};
        wa.override_redirect = True;
        wa.background_pixel = BlackPixel(dpy, s);
        wins[s] = XCreateWindow(dpy, root, 0, 0, DisplayWidth(dpy, s),
                                DisplayHeight(dpy, s), 0, DefaultDepth(dpy, s),
                                CopyFromParent, DefaultVisual(dpy, s),
                                CWOverrideRedirect | CWBackPixel, &wa);
        /* invisible cursor */
        char none[1] = {0};
        XColor black = {0};
        Pixmap bm = XCreateBitmapFromData(dpy, wins[s], none, 1, 1);
        Cursor cur = XCreatePixmapCursor(dpy, bm, bm, &black, &black, 0, 0);
        XDefineCursor(dpy, wins[s], cur);
        XFreePixmap(dpy, bm);
        XSelectInput(dpy, wins[s], ExposureMask | KeyPressMask |
                     VisibilityChangeMask);
        if (rr_event >= 0)
            XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);
        XMapRaised(dpy, wins[s]);
        if (s == scr0)
            w0 = wins[s];
    }
    XSync(dpy, False);

    /* a menu or another locker may hold a grab: retry for 1 s */
    int gp = !GrabSuccess, gk = !GrabSuccess;
    Cursor cur = None;
    for (int i = 0; i < 100; i++) {
        if (gp != GrabSuccess)
            gp = XGrabPointer(dpy, w0, False, ButtonPressMask |
                              ButtonReleaseMask | PointerMotionMask,
                              GrabModeAsync, GrabModeAsync, None, cur,
                              CurrentTime);
        if (gk != GrabSuccess)
            gk = XGrabKeyboard(dpy, w0, True, GrabModeAsync, GrabModeAsync,
                               CurrentTime);
        if (gp == GrabSuccess && gk == GrabSuccess)
            break;
        usleep(10000);
    }
    if (gp != GrabSuccess || gk != GrabSuccess) {
        for (int s = 0; s < nscr; s++)
            XDestroyWindow(dpy, wins[s]);
        XCloseDisplay(dpy);
        die("%s", gk != GrabSuccess ?
            _("cannot grab the keyboard: already locked, or a menu is open") :
            _("cannot grab the pointer: already locked, or a menu is open"));
    }
}

static void setup_x(void) {
    if (!XSupportsLocale())
        setlocale(LC_CTYPE, "C");
    /* local input method only: no IM daemon must see the password */
    XSetLocaleModifiers("@im=none");
    dpy = XOpenDisplay(NULL);
    if (!dpy)
        die(_("cannot open display"));
    int rr_err;
    if (!XRRQueryExtension(dpy, &rr_event, &rr_err))
        rr_event = -1;

    lock_screens();
    find_monitor();

    Visual *vis = DefaultVisual(dpy, scr0);
    Colormap cm = DefaultColormap(dpy, scr0);
    char accent[8];
    accent_read(accent);
    const char *names[C_N] = { COL_BG, COL_FIELD, COL_FG, COL_DIM,
                               accent, COL_ERROR };
    for (int i = 0; i < C_N; i++)
        XftColorAllocName(dpy, vis, cm, names[i], &col[i]);
    font_big = XftFontOpenName(dpy, scr0, "Sans:size=20");
    font_small = XftFontOpenName(dpy, scr0, "Sans:size=12");
    if (!font_big || !font_small)
        die(_("cannot load a font"));

    XIM im = XOpenIM(dpy, NULL, NULL, NULL);
    if (im)
        xic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                        XNClientWindow, w0, XNFocusWindow, w0, NULL);
    update_caps();
}

/* COMMAND runs once locked; double fork so nothing is left to reap. */
static void run_after(char **argv) {
    pid_t p = fork();
    if (p == 0) {
        if (fork() == 0) {
            close(ConnectionNumber(dpy));
            setsid();
            execvp(argv[0], argv);
            fprintf(stderr, "cocon-lock: cannot run %s\n", argv[0]);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0)
        waitpid(p, NULL, 0);
}

/* ---- input ------------------------------------------------------ */

static int try_unlock(void) {
    checking = 1;
    draw();
    pass[plen] = '\0';
    int ok;
    if (!*hash) {
        ok = 1;                 /* no password set, like login(1) */
    } else {
        char *c = crypt(pass, hash);
        ok = c && !strcmp(c, hash);
    }
    wipe(pass, sizeof pass);
    plen = 0;
    checking = 0;
    if (ok)
        return 1;
    fails++;
    int delay = fails <= 1 ? 1 : 1 << (fails - 1);
    if (delay > DELAY_MAX || fails > 6)
        delay = DELAY_MAX;
    wait_until = time(NULL) + delay;
    wrong = 1;
    /* keys typed while crypt() ran are dropped */
    XEvent e;
    while (XCheckMaskEvent(dpy, KeyPressMask | KeyReleaseMask, &e))
        ;
    return 0;
}

/* Returns 1 when unlocked. */
static int key_press(XKeyEvent *ev) {
    char buf[32];
    KeySym ks = NoSymbol;
    Status st;
    int n;
    if (xic)
        n = Xutf8LookupString(xic, ev, buf, sizeof buf, &ks, &st);
    else
        n = XLookupString(ev, buf, sizeof buf, &ks, NULL);
    if (n < 0 || n >= (int)sizeof buf)
        n = 0;

    last_input = time(NULL);
    hidden = 0;
    update_caps();
    if (time(NULL) < wait_until) {
        wipe(buf, sizeof buf);
        return 0;
    }

    if (IsKeypadKey(ks)) {
        if (ks == XK_KP_Enter)
            ks = XK_Return;
        else if (ks >= XK_KP_0 && ks <= XK_KP_9)
            ks = XK_0 + (ks - XK_KP_0);
    }
    if ((ev->state & ControlMask) && (ks == XK_u || ks == XK_U)) {
        wipe(pass, sizeof pass);
        plen = 0;
    } else switch (ks) {
    case XK_Return:
        if (try_unlock())
            return 1;
        break;
    case XK_Escape:
        wipe(pass, sizeof pass);
        plen = 0;
        wrong = 0;
        break;
    case XK_BackSpace:
        while (plen > 0 && (pass[plen - 1] & 0xc0) == 0x80)
            pass[--plen] = 0;
        if (plen > 0)
            pass[--plen] = 0;
        break;
    default:
        if (n > 0 && !iscntrl((unsigned char)buf[0]) &&
            plen + n < PASS_MAX) {
            memcpy(pass + plen, buf, n);
            plen += n;
            wrong = 0;
        }
    }
    wipe(buf, sizeof buf);
    return 0;
}

static void screen_changed(XEvent *ev) {
    XRRUpdateConfiguration(ev);
    for (int s = 0; s < nscr; s++) {
        XMoveResizeWindow(dpy, wins[s], 0, 0, DisplayWidth(dpy, s),
                          DisplayHeight(dpy, s));
        XRaiseWindow(dpy, wins[s]);
    }
    find_monitor();
    XClearWindow(dpy, w0);
    draw();
}

static void event_loop(void) {
    struct pollfd pfd = { ConnectionNumber(dpy), POLLIN, 0 };
    last_input = time(NULL);
    draw();
    for (;;) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (XFilterEvent(&ev, None))
                continue;
            if (rr_event >= 0 && ev.type == rr_event + RRScreenChangeNotify) {
                screen_changed(&ev);
                continue;
            }
            switch (ev.type) {
            case KeyPress:
                if (key_press(&ev.xkey))
                    return;
                draw();
                break;
            case MotionNotify:
            case ButtonPress:
                if (hidden) {
                    hidden = 0;
                    draw();
                }
                last_input = time(NULL);
                break;
            case Expose:
                if (ev.xexpose.count == 0 && ev.xexpose.window == w0)
                    draw();
                break;
            case VisibilityNotify:
                /* something mapped over the lock: back on top */
                if (ev.xvisibility.state != VisibilityUnobscured)
                    XRaiseWindow(dpy, ev.xvisibility.window);
                break;
            }
        }
        poll(&pfd, 1, 1000);
        time_t now = time(NULL);
        if (wrong && wait_until && now <= wait_until)
            draw();             /* countdown, then plain "Wrong password" */
        if (wait_until && now > wait_until)
            wait_until = 0;
        if (!hidden && !plen && now - last_input >= IDLE_HIDE) {
            hidden = 1;
            wrong = 0;
            draw();
        }
    }
}

int main(int argc, char **argv) {
    /* as root: read the hash, protect from OOM, drop root, nothing else */
    int err = read_hash();
    oom_protect();
    drop_root();

    setlocale(LC_ALL, "");
    bindtextdomain(GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);

    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf(_("Usage: cocon-lock [COMMAND [ARG...]]\n"
                 "Lock the X session until the user's password is typed.\n"
                 "COMMAND runs once the screen is locked.\n"));
        return 0;
    }
    switch (err) {
    case E_NOUSER:
        die(_("no passwd entry for this user"));
    case E_NOHASH:
        die(_("cannot read the password hash: is cocon-lock setuid root?"));
    case E_LOCKED:
        die(_("this account has no usable password, not locking"));
    }
    /* Live system, password still login:login: a lock before a suspend
     * guards nothing, the command runs alone (report 292). */
    if (argc > 1 && *live_pass) {
        wipe(hash, strlen(hash));
        execvp(argv[1], argv + 1);
        die(_("cannot run the command"));
    }

    setup_x();
    draw();
    XSync(dpy, False);
    if (argc > 1)
        run_after(argv + 1);
    event_loop();

    wipe(hash, strlen(hash));
    XUngrabKeyboard(dpy, CurrentTime);
    XUngrabPointer(dpy, CurrentTime);
    XCloseDisplay(dpy);
    return 0;
}
