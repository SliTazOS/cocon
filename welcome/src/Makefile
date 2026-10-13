# Makefile for lxtaz-welcome (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0)
LIBS    := $(shell pkg-config --libs gtk+-3.0)

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= lxtaz-welcome
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-welcome

lxtaz-welcome: lxtaz-welcome.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-welcome

install: lxtaz-welcome
	install -Dm755 lxtaz-welcome $(DESTDIR)$(BINDIR)/lxtaz-welcome
	install -Dm644 ../data/lxtaz-welcome.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-welcome.desktop
	install -Dm644 ../data/lxtaz-welcome-autostart.desktop $(DESTDIR)/etc/xdg/autostart/lxtaz-welcome.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-welcome.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-welcome.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-welcome.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-welcome.png; \
	done

.PHONY: all clean install
