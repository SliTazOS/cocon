# Makefile for lxtaz-remote (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-remote
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-remote

lxtaz-remote: lxtaz-remote.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-remote

install: lxtaz-remote
	install -Dm755 lxtaz-remote $(DESTDIR)$(BINDIR)/lxtaz-remote
	install -Dm644 ../data/lxtaz-remote.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-remote.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-remote.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-remote.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-remote.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-remote.png; \
	done

.PHONY: all clean install
