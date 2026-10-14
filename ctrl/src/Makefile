# Makefile for lxtaz-ctrl (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: OpenCode
# Reviewer: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 gio-unix-2.0 x11 xtst)
LIBS    := $(shell pkg-config --libs gtk+-3.0 gio-unix-2.0 x11 xtst) -lpthread

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= lxtaz-ctrl
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-ctrl

lxtaz-ctrl: lxtaz-ctrl.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-ctrl

install: lxtaz-ctrl
	install -Dm755 lxtaz-ctrl $(DESTDIR)$(BINDIR)/lxtaz-ctrl
	install -Dm644 ../data/lxtaz-ctrl.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-ctrl.desktop
	install -Dm755 ../stuff/lxtaz-ctrl-helper $(DESTDIR)$(PREFIX)/libexec/lxtaz-ctrl-helper
	install -Dm644 ../data/lxtaz-ctrl-daemon.desktop $(DESTDIR)/etc/xdg/autostart/lxtaz-ctrl-daemon.desktop
	install -Dm644 ../data/icons/hicolor/32x32/apps/lxtaz-ctrl-dark.png $(DESTDIR)$(DATADIR)/icons/hicolor/32x32/apps/lxtaz-ctrl-dark.png
	install -Dm644 ../data/icons/hicolor/32x32/apps/lxtaz-ctrl-light.png $(DESTDIR)$(DATADIR)/icons/hicolor/32x32/apps/lxtaz-ctrl-light.png

.PHONY: all clean install
