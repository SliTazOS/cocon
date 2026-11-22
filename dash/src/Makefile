# Makefile for lxtaz-dash (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-dash
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-dash

lxtaz-dash: lxtaz-dash.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-dash

install: lxtaz-dash
	install -Dm755 lxtaz-dash $(DESTDIR)$(BINDIR)/lxtaz-dash
	install -Dm644 ../data/lxtaz-dash.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-dash.desktop
	install -Dm644 ../data/lxtaz-dash-daemon.desktop $(DESTDIR)/etc/xdg/autostart/lxtaz-dash-daemon.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-dash.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-dash.svg
	install -Dm644 ../data/icons/hicolor/symbolic/apps/lxtaz-dash-symbolic.svg $(DESTDIR)$(DATADIR)/icons/hicolor/symbolic/apps/lxtaz-dash-symbolic.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-dash.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-dash.png; \
	done

.PHONY: all clean install
