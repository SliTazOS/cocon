# Makefile for lxtaz-shot (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-shot
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-shot

lxtaz-shot: lxtaz-shot.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-shot

install: lxtaz-shot
	install -Dm755 lxtaz-shot $(DESTDIR)$(BINDIR)/lxtaz-shot
	install -Dm644 ../data/lxtaz-shot.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-shot.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-shot.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-shot.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-shot.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-shot.png; \
	done

.PHONY: all clean install
