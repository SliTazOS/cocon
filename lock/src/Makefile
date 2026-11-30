# Makefile for cocon-lock (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags x11 xft xrandr)
LIBS    := $(shell pkg-config --libs x11 xft xrandr) -lcrypt

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin

GETTEXT_PACKAGE ?= cocon-lock
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

WLIBS   := $(shell pkg-config --libs x11 xext xscrnsaver)
SYSCONFDIR ?= /etc

all: cocon-lock cocon-lock-watch

cocon-lock: cocon-lock.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

cocon-lock-watch: cocon-lock-watch.c
	$(CC) $(CFLAGS) -o $@ $< $(WLIBS)

# Test build: fixed password "test", no shadow, not setuid. Never installed.
test: cocon-lock.c
	$(CC) $(CFLAGS) -DLOCK_TEST -o cocon-lock-test $< $(LIBS)

clean:
	rm -f cocon-lock cocon-lock-test cocon-lock-watch

# Setuid root: it reads /etc/shadow, then drops root for good.
install: cocon-lock cocon-lock-watch
	install -Dm4755 cocon-lock $(DESTDIR)$(BINDIR)/cocon-lock
	install -Dm755 cocon-lock-watch $(DESTDIR)$(BINDIR)/cocon-lock-watch
	install -Dm644 ../data/cocon-lock-watch.desktop \
		$(DESTDIR)$(SYSCONFDIR)/xdg/autostart/cocon-lock-watch.desktop

.PHONY: all clean install test
