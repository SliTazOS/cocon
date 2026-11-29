# Makefile for lxtaz-edit (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-edit
LOCALEDIR ?= $(PREFIX)/share/locale
PKGDATADIR ?= $(DATADIR)/lxtaz-edit
HELPDIR ?= $(DATADIR)/doc/lxtaz-edit
VERSION ?= dev
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\" \
           -DPKGDATADIR=\"$(PKGDATADIR)\" -DHELPDIR=\"$(HELPDIR)\" \
           -DVERSION=\"$(VERSION)\"

all: lxtaz-edit

lxtaz-edit: lxtaz-edit.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-edit

install: lxtaz-edit
	install -Dm755 lxtaz-edit $(DESTDIR)$(BINDIR)/lxtaz-edit
	install -d $(DESTDIR)$(PKGDATADIR)/syntax
	install -m644 ../data/syntax/*.nanorc $(DESTDIR)$(PKGDATADIR)/syntax/
	install -d $(DESTDIR)$(PKGDATADIR)/tools
	install -m755 ../data/tools/* $(DESTDIR)$(PKGDATADIR)/tools/
	install -d $(DESTDIR)$(HELPDIR)
	install -m644 ../data/help/*.md $(DESTDIR)$(HELPDIR)/
	install -Dm644 ../data/lxtaz-edit.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-edit.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/lxtaz-edit.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/lxtaz-edit.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/lxtaz-edit.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/lxtaz-edit.png; \
	done

.PHONY: all clean install
