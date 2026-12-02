/*
 * cocon-session - session leader of the Cocon desktop (replaces lxsession).
 *
 * - Session environment: /etc/profile.d, a D-Bus session bus when the
 *   login manager did not start one, XDG_CURRENT_DESKTOP=Cocon.
 * - Window manager first (wm= in session.conf, openbox by default), then
 *   the XDG autostart entries once the window manager is up.
 * - XSETTINGS manager: publishes the GTK settings.ini keys (theme, icons,
 *   font, cursor, Xft) and follows the file with inotify, so a theme
 *   change reaches the running applications without a reload command.
 * - Respawn: an entry with X-Cocon-Respawn=true (and the window manager)
 *   is started again when it crashes (fatal signal or exit status not 0),
 *   3 times a minute at most. Exit 0 or SIGTERM/KILL/INT/HUP is a choice,
 *   left alone; a clean window manager exit (Openbox "Exit") ends the
 *   session.
 * - SIGTERM (cocon-logout, `cocon-session --logout`) ends the session:
 *   children get SIGTERM, then the session exits and X goes with it.
 *
 * Plain C and libX11: one poll() loop on X, inotify, a signal pipe.
 *
 * Copyright (C) 2026 SliTaz GNU/Linux - BSD License
 * Author: Christophe Lincoln <pankso@slitaz.org>
 * AI assistant: Claude (Anthropic)
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>

#ifndef VERSION
#define VERSION "dev"
#endif

#define DESKTOP "Cocon"
#define SYS_CONF "/etc/cocon/session.conf"
#define SYS_GTK "/etc/xdg/gtk-3.0/settings.ini"
#define MAX_CHILD 64
#define RESPAWN_MAX 3       /* crashes ... */
#define RESPAWN_WINDOW 60   /* ... per this many seconds */
#define WM_WAIT_MS 3000     /* autostart waits this long for the WM */
#define TERM_WAIT_MS 2000   /* children get this long after SIGTERM */
#define RELOAD_DELAY_MS 200 /* settings.ini written in several steps */

static void msg(const char *fmt, ...) {
	va_list ap;
	fputs("cocon-session: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

typedef long long ms_t; /* 64-bit on i486 too */

static ms_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (ms_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static char *trim(char *s) {
	while (isspace((unsigned char)*s))
		s++;
	char *e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1]))
		*--e = '\0';
	return s;
}

static const char *config_home(void) {
	static char buf[PATH_MAX];
	const char *c = getenv("XDG_CONFIG_HOME");
	if (c && *c == '/')
		return c;
	snprintf(buf, sizeof buf, "%s/.config", getenv("HOME") ? getenv("HOME") : "");
	return buf;
}

/* ---------- children ---------- */

typedef struct {
	pid_t pid;
	char *cmd;     /* sh -c command */
	char *name;    /* for the log */
	int respawn;
	int is_wm;
	ms_t win_start; /* respawn window */
	int crashes;
} Child;

static Child kids[MAX_CHILD];
static int nkids;

static pid_t spawn(const char *cmd) {
	/* signals blocked until the child has its own handlers back: one
	 * landing in between would run on_signal in the child */
	sigset_t all, old;
	sigfillset(&all);
	sigprocmask(SIG_SETMASK, &all, &old);
	pid_t pid = fork();
	if (pid == 0) {
		sigset_t none;
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		setsid(); /* own group: a crash does not take the session down */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	sigprocmask(SIG_SETMASK, &old, NULL);
	if (pid < 0)
		msg("fork failed for %s: %s", cmd, strerror(errno));
	return pid;
}

static Child *child_add(const char *name, const char *cmd, int respawn, int is_wm) {
	if (nkids >= MAX_CHILD) {
		msg("too many children, %s not started", name);
		return NULL;
	}
	Child *c = &kids[nkids];
	c->pid = spawn(cmd);
	if (c->pid <= 0)
		return NULL;
	c->cmd = strdup(cmd);
	c->name = strdup(name);
	c->respawn = respawn;
	c->is_wm = is_wm;
	c->win_start = now_ms();
	c->crashes = 0;
	nkids++;
	return c;
}

/* ---------- configuration ---------- */

static char wm_cmd[256] = "openbox";

static void conf_read(const char *path) {
	FILE *f = fopen(path, "r");
	char line[512];
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		char *l = trim(line), *eq;
		if (!*l || *l == '#' || !(eq = strchr(l, '=')))
			continue;
		*eq = '\0';
		char *k = trim(l), *v = trim(eq + 1);
		if (!strcmp(k, "wm"))
			snprintf(wm_cmd, sizeof wm_cmd, "%s", v);
	}
	fclose(f);
}

/* ---------- XDG autostart ---------- */

/* "a;b;c;" contains item */
static int list_has(const char *list, const char *item) {
	size_t n = strlen(item);
	for (const char *p = list; *p;) {
		const char *e = strchr(p, ';');
		size_t len = e ? (size_t)(e - p) : strlen(p);
		if (len == n && !strncmp(p, item, n))
			return 1;
		if (!e)
			break;
		p = e + 1;
	}
	return 0;
}

static int in_path(const char *prog) {
	if (strchr(prog, '/'))
		return access(prog, X_OK) == 0;
	const char *path = getenv("PATH");
	char buf[PATH_MAX];
	if (!path)
		path = "/usr/bin:/bin";
	while (*path) {
		const char *e = strchr(path, ':');
		size_t len = e ? (size_t)(e - path) : strlen(path);
		snprintf(buf, sizeof buf, "%.*s/%s", (int)len, path, prog);
		if (access(buf, X_OK) == 0)
			return 1;
		if (!e)
			break;
		path = e + 1;
	}
	return 0;
}

/* Exec without the field codes (%f %u ...), "%%" becomes "%" */
static void exec_strip(char *dst, size_t size, const char *src) {
	size_t n = 0;
	for (const char *p = src; *p && n + 1 < size; p++) {
		if (*p == '%' && p[1]) {
			if (p[1] == '%')
				dst[n++] = '%';
			p++;
			continue;
		}
		dst[n++] = *p;
	}
	while (n && dst[n - 1] == ' ')
		n--;
	dst[n] = '\0';
}

/* Read one .desktop file and start it when it belongs to this session */
static void autostart_file(const char *path, const char *name) {
	FILE *f = fopen(path, "r");
	char line[4096], exec[1024] = "", tryexec[512] = "";
	char only[256] = "", not[256] = "";
	int in_entry = 0, hidden = 0, disabled = 0, respawn = 0, app = 1, term = 0;
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		char *l = trim(line), *eq;
		if (*l == '[') {
			in_entry = !strcmp(l, "[Desktop Entry]");
			continue;
		}
		if (!in_entry || *l == '#' || !(eq = strchr(l, '=')))
			continue;
		*eq = '\0';
		char *k = trim(l), *v = trim(eq + 1);
		int yes = !strcmp(v, "true");
		if (!strcmp(k, "Exec"))
			snprintf(exec, sizeof exec, "%s", v);
		else if (!strcmp(k, "TryExec"))
			snprintf(tryexec, sizeof tryexec, "%s", v);
		else if (!strcmp(k, "OnlyShowIn"))
			snprintf(only, sizeof only, "%s", v);
		else if (!strcmp(k, "NotShowIn"))
			snprintf(not, sizeof not, "%s", v);
		else if (!strcmp(k, "Hidden"))
			hidden = yes;
		else if (!strcmp(k, "Terminal"))
			term = yes;
		else if (!strcmp(k, "Type"))
			app = !strcmp(v, "Application");
		else if (!strcmp(k, "X-GNOME-Autostart-enabled"))
			disabled = !strcmp(v, "false");
		else if (!strcmp(k, "X-Cocon-Respawn"))
			respawn = yes;
	}
	fclose(f);
	if (hidden || disabled || term || !app || !*exec)
		return;
	if (*only && !list_has(only, DESKTOP))
		return;
	if (*not && list_has(not, DESKTOP))
		return;
	if (*tryexec && !in_path(tryexec))
		return;
	char cmd[1100], clean[1024];
	exec_strip(clean, sizeof clean, exec);
	snprintf(cmd, sizeof cmd, "exec %s", clean);
	msg("autostart %s", name);
	child_add(name, cmd, respawn, 0);
}

/* Names already seen: a user entry hides the system one of the same name */
static char **seen;
static int nseen;

static int seen_add(const char *name) {
	for (int i = 0; i < nseen; i++)
		if (!strcmp(seen[i], name))
			return 0;
	char **s = realloc(seen, (nseen + 1) * sizeof *s);
	if (!s)
		return 0;
	seen = s;
	seen[nseen++] = strdup(name);
	return 1;
}

static void autostart_dir(const char *dir) {
	DIR *d = opendir(dir);
	struct dirent *e;
	char path[PATH_MAX];
	if (!d)
		return;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name);
		if (n < 9 || strcmp(e->d_name + n - 8, ".desktop"))
			continue;
		if (!seen_add(e->d_name))
			continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		autostart_file(path, e->d_name);
	}
	closedir(d);
}

static void autostart(void) {
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s/autostart", config_home());
	autostart_dir(dir);
	const char *dirs = getenv("XDG_CONFIG_DIRS");
	if (!dirs || !*dirs)
		dirs = "/etc/xdg";
	while (*dirs) {
		const char *e = strchr(dirs, ':');
		size_t len = e ? (size_t)(e - dirs) : strlen(dirs);
		snprintf(dir, sizeof dir, "%.*s/autostart", (int)len, dirs);
		autostart_dir(dir);
		if (!e)
			break;
		dirs = e + 1;
	}
}

/* ---------- XSETTINGS ---------- */

/* settings.ini key -> XSETTINGS name, 's'tring or 'i'nteger */
static const struct { const char *ini, *xs; char type; } xmap[] = {
	{ "gtk-theme-name", "Net/ThemeName", 's' },
	{ "gtk-icon-theme-name", "Net/IconThemeName", 's' },
	{ "gtk-sound-theme-name", "Net/SoundThemeName", 's' },
	{ "gtk-font-name", "Gtk/FontName", 's' },
	{ "gtk-key-theme-name", "Gtk/KeyThemeName", 's' },
	{ "gtk-cursor-theme-name", "Gtk/CursorThemeName", 's' },
	{ "gtk-cursor-theme-size", "Gtk/CursorThemeSize", 'i' },
	{ "gtk-decoration-layout", "Gtk/DecorationLayout", 's' },
	{ "gtk-button-images", "Gtk/ButtonImages", 'i' },
	{ "gtk-menu-images", "Gtk/MenuImages", 'i' },
	{ "gtk-enable-event-sounds", "Net/EnableEventSounds", 'i' },
	{ "gtk-enable-input-feedback-sounds", "Net/EnableInputFeedbackSounds", 'i' },
	{ "gtk-cursor-blink", "Net/CursorBlink", 'i' },
	{ "gtk-cursor-blink-time", "Net/CursorBlinkTime", 'i' },
	{ "gtk-double-click-time", "Net/DoubleClickTime", 'i' },
	{ "gtk-xft-antialias", "Xft/Antialias", 'i' },
	{ "gtk-xft-hinting", "Xft/Hinting", 'i' },
	{ "gtk-xft-hintstyle", "Xft/HintStyle", 's' },
	{ "gtk-xft-rgba", "Xft/RGBA", 's' },
	{ "gtk-xft-dpi", "Xft/DPI", 'i' },
};
#define NXMAP (sizeof xmap / sizeof xmap[0])

static char *xval[NXMAP];      /* current values, NULL = unset */
static unsigned long xserial[NXMAP]; /* serial of the last change */
static unsigned long serial;

static Display *dpy;
static Window xs_win;
static Atom a_settings, a_selection, a_manager, a_wm_check;
static char gtk_dir[PATH_MAX], gtk_ini[PATH_MAX];

static void ini_read(const char *path, char **vals) {
	FILE *f = fopen(path, "r");
	char line[1024];
	int in_settings = 0;
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		char *l = trim(line), *eq;
		if (*l == '[') {
			in_settings = !strcmp(l, "[Settings]");
			continue;
		}
		if (!in_settings || *l == '#' || *l == ';' || !(eq = strchr(l, '=')))
			continue;
		*eq = '\0';
		char *k = trim(l), *v = trim(eq + 1);
		size_t n = strlen(v);
		if (n >= 2 && *v == '"' && v[n - 1] == '"') { /* "DejaVu Sans 11" */
			v[n - 1] = '\0';
			v++;
		}
		for (size_t i = 0; i < NXMAP; i++)
			if (!strcmp(k, xmap[i].ini)) {
				free(vals[i]);
				vals[i] = strdup(v);
			}
	}
	fclose(f);
}

static void put32(unsigned char **p, unsigned long v) {
	unsigned int x = v;
	memcpy(*p, &x, 4);
	*p += 4;
}

static size_t pad4(size_t n) { return (n + 3) & ~(size_t)3; }

/* Build and set the _XSETTINGS_SETTINGS property (host byte order) */
static void xs_publish(void) {
	size_t size = 12;
	int count = 0;
	for (size_t i = 0; i < NXMAP; i++) {
		if (!xval[i])
			continue;
		size += 8 + pad4(strlen(xmap[i].xs));
		size += xmap[i].type == 's' ? 4 + pad4(strlen(xval[i])) : 4;
		count++;
	}
	unsigned char *buf = calloc(1, size), *p = buf;
	if (!buf)
		return;
	unsigned int one = 1;
	*p = *(unsigned char *)&one ? LSBFirst : MSBFirst;
	p += 4;
	put32(&p, serial);
	put32(&p, count);
	for (size_t i = 0; i < NXMAP; i++) {
		if (!xval[i])
			continue;
		unsigned short nlen = strlen(xmap[i].xs);
		*p = xmap[i].type == 's' ? 1 : 0; /* XSettingsTypeString : Integer */
		p += 2;
		memcpy(p, &nlen, 2);
		p += 2;
		memcpy(p, xmap[i].xs, nlen);
		p += pad4(nlen);
		put32(&p, xserial[i]);
		if (xmap[i].type == 's') {
			size_t vlen = strlen(xval[i]);
			put32(&p, vlen);
			memcpy(p, xval[i], vlen);
			p += pad4(vlen);
		} else {
			const char *v = xval[i];
			long n = !strcmp(v, "true") ? 1 : !strcmp(v, "false") ? 0 : strtol(v, NULL, 10);
			put32(&p, (unsigned long)n);
		}
	}
	XChangeProperty(dpy, xs_win, a_settings, a_settings, 8, PropModeReplace,
		buf, size);
	XFlush(dpy);
	free(buf);
}

/* Read the system then the user settings.ini, publish what changed */
static void xs_load(void) {
	char *vals[NXMAP] = { 0 };
	int changed = 0;
	ini_read(SYS_GTK, vals);
	ini_read(gtk_ini, vals);
	serial++;
	for (size_t i = 0; i < NXMAP; i++) {
		int same = (!vals[i] && !xval[i])
			|| (vals[i] && xval[i] && !strcmp(vals[i], xval[i]));
		if (same) {
			free(vals[i]);
			continue;
		}
		free(xval[i]);
		xval[i] = vals[i];
		xserial[i] = serial;
		changed = 1;
	}
	if (changed && xs_win)
		xs_publish();
}

/* Take the XSETTINGS selection of screen 0, unless someone holds it */
static void xs_start(void) {
	char sel[32];
	int scr = DefaultScreen(dpy);
	Window root = RootWindow(dpy, scr);
	snprintf(sel, sizeof sel, "_XSETTINGS_S%d", scr);
	a_selection = XInternAtom(dpy, sel, False);
	a_settings = XInternAtom(dpy, "_XSETTINGS_SETTINGS", False);
	a_manager = XInternAtom(dpy, "MANAGER", False);
	if (XGetSelectionOwner(dpy, a_selection) != None) {
		msg("an XSETTINGS manager is already running, not starting ours");
		return;
	}
	xs_win = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
	XSelectInput(dpy, xs_win, PropertyChangeMask);
	/* a timestamp for the selection: a property change on our window */
	XChangeProperty(dpy, xs_win, a_settings, a_settings, 8, PropModeAppend, NULL, 0);
	Time t = CurrentTime;
	XEvent ev;
	XWindowEvent(dpy, xs_win, PropertyChangeMask, &ev);
	t = ev.xproperty.time;
	XSetSelectionOwner(dpy, a_selection, xs_win, t);
	if (XGetSelectionOwner(dpy, a_selection) != xs_win) {
		msg("could not take the XSETTINGS selection");
		XDestroyWindow(dpy, xs_win);
		xs_win = 0;
		return;
	}
	xs_publish();
	XClientMessageEvent cm = { 0 };
	cm.type = ClientMessage;
	cm.window = root;
	cm.message_type = a_manager;
	cm.format = 32;
	cm.data.l[0] = t;
	cm.data.l[1] = a_selection;
	cm.data.l[2] = xs_win;
	XSendEvent(dpy, root, False, StructureNotifyMask, (XEvent *)&cm);
	XFlush(dpy);
}

static Window check_prop(Window w) {
	Atom type;
	int fmt;
	unsigned long n, after;
	unsigned char *data = NULL;
	Window r = None;
	if (XGetWindowProperty(dpy, w, a_wm_check, 0, 1, False, XA_WINDOW,
			&type, &fmt, &n, &after, &data) == Success && data && n == 1)
		memcpy(&r, data, sizeof r); /* format 32: a long per item */
	if (data)
		XFree(data);
	return r;
}

/* EWMH: the root property names a window that names itself. A dead WM
 * leaves the root property behind when X is not reset: its window is
 * gone (BadWindow, ignored by x_error) and the check fails. */
static int wm_running(void) {
	Window w = check_prop(DefaultRootWindow(dpy));
	if (w == None)
		return 0;
	XSync(dpy, False);
	return check_prop(w) == w;
}

/* ---------- signals and main loop ---------- */

static int sig_pipe[2];

static void on_signal(int sig) {
	int e = errno;
	unsigned char c = sig;
	if (write(sig_pipe[1], &c, 1) < 0) {
		/* pipe full: a signal is already pending */
	}
	errno = e;
}

/* Xlib's default handler exits: a protocol error must not end the
 * session (BadWindow of a stale WM check window is expected) */
static int x_error(Display *d, XErrorEvent *e) {
	(void)d;
	if (e->error_code != BadWindow)
		msg("X error %d (request %d)", e->error_code, e->request_code);
	return 0;
}

static int x_io_error(Display *d) {
	(void)d;
	msg("X connection lost, ending the session");
	for (int i = 0; i < nkids; i++)
		if (kids[i].pid > 0)
			kill(-kids[i].pid, SIGTERM);
	_exit(0);
}

static void end_session(void) {
	msg("ending the session");
	for (int i = 0; i < nkids; i++)
		if (kids[i].pid > 0)
			kill(-kids[i].pid, SIGTERM);
	ms_t until = now_ms() + TERM_WAIT_MS;
	for (;;) {
		int left = 0;
		pid_t pid;
		while ((pid = waitpid(-1, NULL, WNOHANG)) > 0)
			for (int i = 0; i < nkids; i++)
				if (kids[i].pid == pid)
					kids[i].pid = 0;
		for (int i = 0; i < nkids; i++)
			if (kids[i].pid > 0)
				left = 1;
		if (!left)
			break;
		if (now_ms() >= until) {
			for (int i = 0; i < nkids; i++)
				if (kids[i].pid > 0)
					kill(-kids[i].pid, SIGKILL);
			break;
		}
		usleep(50000);
	}
	exit(0);
}

/* A child left: respawn it, end the session, or forget it */
static void child_exited(Child *c, int status) {
	/* killed on purpose (kill, logout, OOM) is not a crash */
	int sig = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
	int crashed = WIFEXITED(status) ? WEXITSTATUS(status) != 0
		: sig != SIGTERM && sig != SIGKILL && sig != SIGINT && sig != SIGHUP;
	c->pid = 0;
	if (c->is_wm && !crashed) {
		msg("window manager exited");
		end_session();
	}
	if (!c->respawn || !crashed)
		return;
	ms_t now = now_ms();
	if (now - c->win_start > RESPAWN_WINDOW * 1000LL) {
		c->win_start = now;
		c->crashes = 0;
	}
	if (++c->crashes > RESPAWN_MAX) {
		msg("%s crashed %d times in %d s, not restarted", c->name,
			c->crashes, RESPAWN_WINDOW);
		return;
	}
	msg("%s crashed, restarting it", c->name);
	c->pid = spawn(c->cmd);
}

static void reap(void) {
	pid_t pid;
	int status;
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
		for (int i = 0; i < nkids; i++)
			if (kids[i].pid == pid) {
				child_exited(&kids[i], status);
				break;
			}
}

/* Signal the running session (--reload, --logout) */
static int signal_session(int sig) {
	const char *p = getenv("COCON_SESSION_PID");
	pid_t pid = p ? (pid_t)atoi(p) : 0;
	char path[64], comm[32] = "";
	FILE *f;
	/* a stale variable must not signal a recycled pid */
	snprintf(path, sizeof path, "/proc/%d/comm", (int)pid);
	if (pid > 1 && (f = fopen(path, "r"))) {
		if (!fgets(comm, sizeof comm, f))
			comm[0] = '\0';
		fclose(f);
	}
	if (strcmp(trim(comm), "cocon-session") || kill(pid, sig) < 0) {
		fprintf(stderr, "cocon-session: no running Cocon session\n");
		return 1;
	}
	return 0;
}

static void usage(void) {
	printf("Usage: cocon-session [--reload | --logout | --version]\n"
		"  (no option)  start the Cocon desktop session\n"
		"  --reload     publish settings.ini again (theme, font, cursor)\n"
		"  --logout     end the running session\n");
}

/*
 * Stage 1, before anything: the variables of /etc/profile.d as a login
 * shell would set them (the login manager reads only /etc/locale.conf),
 * and a session bus when none was started. Done by a shell, then this
 * program again with _COCON_SESSION_ENV set.
 */
static void stage_env(const char *self) {
	if (getenv("_COCON_SESSION_ENV"))
		return;
	setenv("_COCON_SESSION_ENV", "1", 1);
	/* A script is tried in a subshell first: a syntax error or an exit
	 * in it would kill this shell and the login with it. A bus that
	 * cannot start leaves the session without one, not without desktop. */
	execl("/bin/sh", "sh", "-c",
		"for f in /etc/profile.d/*.sh; do "
		"[ -r \"$f\" ] && (. \"$f\") >/dev/null 2>&1 </dev/null && . \"$f\"; done; "
		"if [ -z \"$DBUS_SESSION_BUS_ADDRESS\" ] && command -v dbus-launch >/dev/null; then "
		"eval \"$(dbus-launch --sh-syntax --exit-with-session)\"; fi; exec \"$0\"",
		self, (char *)NULL);
	msg("cannot run /bin/sh: %s", strerror(errno));
}

int main(int argc, char **argv) {
	if (argc > 1) {
		if (!strcmp(argv[1], "--reload"))
			return signal_session(SIGHUP);
		if (!strcmp(argv[1], "--logout"))
			return signal_session(SIGTERM);
		if (!strcmp(argv[1], "--version")) {
			printf("cocon-session %s\n", VERSION);
			return 0;
		}
		usage();
		return !strcmp(argv[1], "--help") ? 0 : 1;
	}

	if (!getenv("DISPLAY")) {
		msg("no DISPLAY: run it from the login manager or startx");
		return 1;
	}
	char self[PATH_MAX];
	ssize_t sl = readlink("/proc/self/exe", self, sizeof self - 1);
	if (sl > 0) {
		self[sl] = '\0';
		stage_env(self);
	}
	unsetenv("_COCON_SESSION_ENV");

	char pid[16];
	snprintf(pid, sizeof pid, "%d", (int)getpid());
	setenv("COCON_SESSION_PID", pid, 1);
	setenv("XDG_CURRENT_DESKTOP", DESKTOP, 1);
	setenv("XDG_SESSION_DESKTOP", "cocon", 1);
	setenv("DESKTOP_SESSION", DESKTOP, 1);
	setenv("XDG_CONFIG_HOME", config_home(), 1);
	setenv("XDG_MENU_PREFIX", "lxde-", 1);

	char path[PATH_MAX];
	conf_read(SYS_CONF);
	snprintf(path, sizeof path, "%s/cocon/session.conf", config_home());
	conf_read(path);

	/* The home left by an upgrade (LXTaz name, old openbox keybinds) */
	if (in_path("cocon-setup")) {
		pid_t p = spawn("cocon-setup --migrate >/dev/null 2>&1; "
			"cocon-setup --fix-openbox >/dev/null 2>&1");
		/* 10 s at most: a stuck migration must not block the login */
		for (int i = 0; p > 0 && i < 200 && waitpid(p, NULL, WNOHANG) == 0; i++)
			usleep(50000);
	}

	if (pipe2(sig_pipe, O_CLOEXEC | O_NONBLOCK) < 0) {
		msg("pipe: %s", strerror(errno));
		return 1;
	}
	struct sigaction sa = { 0 };
	sa.sa_handler = on_signal;
	sa.sa_flags = SA_RESTART;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGCHLD, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if (!(dpy = XOpenDisplay(NULL))) {
		msg("cannot open display %s", getenv("DISPLAY"));
		return 1;
	}
	fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC);
	XSetIOErrorHandler(x_io_error);
	XSetErrorHandler(x_error);
	a_wm_check = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);
	XSelectInput(dpy, DefaultRootWindow(dpy), PropertyChangeMask);

	/* XSETTINGS from settings.ini, followed with inotify */
	snprintf(gtk_dir, sizeof gtk_dir, "%s/gtk-3.0", config_home());
	snprintf(gtk_ini, sizeof gtk_ini, "%s/settings.ini", gtk_dir);
	mkdir(config_home(), 0755);
	mkdir(gtk_dir, 0755);
	xs_load();
	xs_start();
	int ino = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (ino >= 0 && inotify_add_watch(ino, gtk_dir,
			IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE) < 0) {
		close(ino);
		ino = -1;
	}

	/* Cursor theme for the X clients that do not read XSETTINGS */
	for (size_t i = 0; i < NXMAP; i++) {
		if (!xval[i])
			continue;
		if (!strcmp(xmap[i].ini, "gtk-cursor-theme-name"))
			setenv("XCURSOR_THEME", xval[i], 0);
		else if (!strcmp(xmap[i].ini, "gtk-cursor-theme-size"))
			setenv("XCURSOR_SIZE", xval[i], 0);
	}

	/* Window manager first, the autostart when it is up */
	ms_t wm_deadline = 0;
	if (strcmp(wm_cmd, "none") && !wm_running()) {
		char cmd[300];
		snprintf(cmd, sizeof cmd, "exec %s", wm_cmd);
		msg("window manager: %s", wm_cmd);
		child_add(wm_cmd, cmd, 1, 1);
		wm_deadline = now_ms() + WM_WAIT_MS;
	} else {
		autostart();
	}

	ms_t reload_at = 0;
	for (;;) {
		struct pollfd fds[3] = {
			{ ConnectionNumber(dpy), POLLIN, 0 },
			{ sig_pipe[0], POLLIN, 0 },
			{ ino, POLLIN, 0 },
		};
		ms_t timeout = -1, now;
		XFlush(dpy);
		if (!XPending(dpy)) {
			now = now_ms();
			if (wm_deadline)
				timeout = wm_deadline > now ? wm_deadline - now : 0;
			if (reload_at && (timeout < 0 || reload_at - now < timeout))
				timeout = reload_at > now ? reload_at - now : 0;
			if (poll(fds, ino >= 0 ? 3 : 2, (int)timeout) < 0 && errno != EINTR)
				msg("poll: %s", strerror(errno));
		}

		while (XPending(dpy)) {
			XEvent ev;
			XNextEvent(dpy, &ev);
			if (ev.type == PropertyNotify && ev.xproperty.atom == a_wm_check
					&& wm_deadline && wm_running()) {
				wm_deadline = 0;
				autostart();
			} else if (ev.type == SelectionClear && ev.xselectionclear.window == xs_win) {
				msg("XSETTINGS selection taken by another manager");
				XDestroyWindow(dpy, xs_win);
				xs_win = 0;
			}
		}

		unsigned char sig;
		while (read(sig_pipe[0], &sig, 1) == 1) {
			if (sig == SIGCHLD)
				reap();
			else if (sig == SIGHUP)
				xs_load();
			else
				end_session();
		}

		if (ino >= 0 && (fds[2].revents & POLLIN)) {
			char buf[4096]
				__attribute__((aligned(__alignof__(struct inotify_event))));
			ssize_t n;
			while ((n = read(ino, buf, sizeof buf)) > 0)
				for (char *p = buf; p < buf + n;) {
					struct inotify_event *ie = (struct inotify_event *)p;
					if (ie->len && !strcmp(ie->name, "settings.ini"))
						reload_at = now_ms() + RELOAD_DELAY_MS;
					p += sizeof *ie + ie->len;
				}
		}

		now = now_ms();
		if (reload_at && now >= reload_at) {
			reload_at = 0;
			xs_load();
		}
		if (wm_deadline && now >= wm_deadline) {
			msg("window manager not up after %d ms, starting the autostart",
				WM_WAIT_MS);
			wm_deadline = 0;
			autostart();
		}
	}
}
