# Makefile for lxtaz-dock (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: OpenCode
# Reviewer: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 gio-unix-2.0 x11)
LIBS    := $(shell pkg-config --libs gtk+-3.0 gio-unix-2.0 x11) -lm

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= lxtaz-dock
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-dock

lxtaz-dock: lxtaz-dock.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-dock

install: lxtaz-dock
	install -Dm755 lxtaz-dock $(DESTDIR)$(BINDIR)/lxtaz-dock
	install -Dm644 ../data/lxtaz-dock.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-dock.desktop
	install -Dm644 ../data/lxtaz-dock-daemon.desktop $(DESTDIR)/etc/xdg/autostart/lxtaz-dock-daemon.desktop
	install -Dm644 ../data/favorites $(DESTDIR)/etc/xdg/lxtaz/favorites
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-dock.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-dock.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-dock.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-dock.png; \
	done

.PHONY: all clean install
