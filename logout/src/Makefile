# Makefile for lxtaz-logout (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-logout
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-logout

lxtaz-logout: lxtaz-logout.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-logout

install: lxtaz-logout
	install -Dm755 lxtaz-logout $(DESTDIR)$(BINDIR)/lxtaz-logout
	install -Dm644 ../data/lxtaz-logout.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-logout.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-logout.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-logout.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-logout.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-logout.png; \
	done

.PHONY: all clean install
