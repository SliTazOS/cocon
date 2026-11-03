# Makefile for lxtaz-mon (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-mon
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-mon

lxtaz-mon: lxtaz-mon.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-mon

install: lxtaz-mon
	install -Dm755 lxtaz-mon $(DESTDIR)$(BINDIR)/lxtaz-mon
	install -Dm644 ../data/lxtaz-mon.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-mon.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-mon.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-mon.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-mon.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-mon.png; \
	done

.PHONY: all clean install
