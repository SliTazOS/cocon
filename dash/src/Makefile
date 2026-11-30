# Makefile for cocon-dash (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-dash
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-dash

cocon-dash: cocon-dash.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-dash

install: cocon-dash
	install -Dm755 cocon-dash $(DESTDIR)$(BINDIR)/cocon-dash
	install -Dm644 ../data/cocon-dash.desktop $(DESTDIR)$(DATADIR)/applications/cocon-dash.desktop
	install -Dm644 ../data/cocon-dash-daemon.desktop $(DESTDIR)/etc/xdg/autostart/cocon-dash-daemon.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-dash.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-dash.svg
	install -Dm644 ../data/icons/hicolor/symbolic/apps/cocon-dash-symbolic.svg $(DESTDIR)$(DATADIR)/icons/hicolor/symbolic/apps/cocon-dash-symbolic.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-dash.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-dash.png; \
	done

.PHONY: all clean install
