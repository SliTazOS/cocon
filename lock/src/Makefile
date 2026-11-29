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

all: lxtaz-lock

lxtaz-lock: lxtaz-lock.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

# Test build: fixed password "test", no shadow, not setuid. Never installed.
test: lxtaz-lock.c
	$(CC) $(CFLAGS) -DLOCK_TEST -o lxtaz-lock-test $< $(LIBS)

clean:
	rm -f lxtaz-lock lxtaz-lock-test

# Setuid root: it reads /etc/shadow, then drops root for good.
install: lxtaz-lock
	install -Dm4755 lxtaz-lock $(DESTDIR)$(BINDIR)/lxtaz-lock

.PHONY: all clean install test
