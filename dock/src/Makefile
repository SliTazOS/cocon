# Makefile for cocon-dock (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: OpenCode
# Reviewer: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 gio-unix-2.0 x11 xi)
LIBS    := $(shell pkg-config --libs gtk+-3.0 gio-unix-2.0 x11 xi) -lm

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= cocon-dock
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-dock

cocon-dock: cocon-dock.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-dock

check:
	@bin=/tmp/cocon-dock-check.$$$$; \
	trap 'rm -f "$$bin"' 0 1 2 15; \
	$(CC) $(CFLAGS) -o "$$bin" ../tests/test_bottom.c $(LIBS) && "$$bin"

install: cocon-dock
	install -Dm755 cocon-dock $(DESTDIR)$(BINDIR)/cocon-dock
	install -Dm644 ../data/cocon-dock-daemon.desktop $(DESTDIR)/etc/xdg/autostart/cocon-dock-daemon.desktop
	install -Dm644 ../data/favorites $(DESTDIR)$(DATADIR)/cocon/favorites
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-dock.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-dock.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-dock.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-dock.png; \
	done

.PHONY: all clean check install
