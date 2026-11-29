# Makefile for lxtaz-lock (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-lock
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

WLIBS   := $(shell pkg-config --libs x11 xext xscrnsaver)
SYSCONFDIR ?= /etc

all: lxtaz-lock lxtaz-lock-watch

lxtaz-lock: lxtaz-lock.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

lxtaz-lock-watch: lxtaz-lock-watch.c
	$(CC) $(CFLAGS) -o $@ $< $(WLIBS)

# Test build: fixed password "test", no shadow, not setuid. Never installed.
test: lxtaz-lock.c
	$(CC) $(CFLAGS) -DLOCK_TEST -o lxtaz-lock-test $< $(LIBS)

clean:
	rm -f lxtaz-lock lxtaz-lock-test lxtaz-lock-watch

# Setuid root: it reads /etc/shadow, then drops root for good.
install: lxtaz-lock lxtaz-lock-watch
	install -Dm4755 lxtaz-lock $(DESTDIR)$(BINDIR)/lxtaz-lock
	install -Dm755 lxtaz-lock-watch $(DESTDIR)$(BINDIR)/lxtaz-lock-watch
	install -Dm644 ../data/lxtaz-lock-watch.desktop \
		$(DESTDIR)$(SYSCONFDIR)/xdg/autostart/lxtaz-lock-watch.desktop

.PHONY: all clean install test
