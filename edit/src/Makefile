# Makefile for cocon-edit (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-edit
LOCALEDIR ?= $(PREFIX)/share/locale
PKGDATADIR ?= $(DATADIR)/cocon-edit
HELPDIR ?= $(DATADIR)/doc/cocon-edit
VERSION ?= dev
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\" \
           -DPKGDATADIR=\"$(PKGDATADIR)\" -DHELPDIR=\"$(HELPDIR)\" \
           -DVERSION=\"$(VERSION)\"

all: cocon-edit

cocon-edit: cocon-edit.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-edit

install: cocon-edit
	install -Dm755 cocon-edit $(DESTDIR)$(BINDIR)/cocon-edit
	install -d $(DESTDIR)$(PKGDATADIR)/syntax
	install -m644 ../data/syntax/*.nanorc $(DESTDIR)$(PKGDATADIR)/syntax/
	install -d $(DESTDIR)$(PKGDATADIR)/tools
	install -m755 ../data/tools/* $(DESTDIR)$(PKGDATADIR)/tools/
	install -d $(DESTDIR)$(HELPDIR)
	install -m644 ../data/help/*.md $(DESTDIR)$(HELPDIR)/
	install -Dm644 ../data/cocon-edit.desktop $(DESTDIR)$(DATADIR)/applications/cocon-edit.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-edit.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-edit.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-edit.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-edit.png; \
	done

.PHONY: all clean install
