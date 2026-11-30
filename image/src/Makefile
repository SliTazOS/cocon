# Makefile for cocon-image (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0)
LIBS    := $(shell pkg-config --libs gtk+-3.0) -lm

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= cocon-image
LOCALEDIR ?= $(PREFIX)/share/locale
PKGDATADIR ?= $(DATADIR)/cocon-image
VERSION ?= dev
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\" \
           -DVERSION=\"$(VERSION)\" -DPKGDATADIR=\"$(PKGDATADIR)\"

all: cocon-image

cocon-image: cocon-image.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-image

install: cocon-image
	install -Dm755 cocon-image $(DESTDIR)$(BINDIR)/cocon-image
	install -d $(DESTDIR)$(PKGDATADIR)/plugins
	install -m755 ../data/plugins/* $(DESTDIR)$(PKGDATADIR)/plugins/
	install -Dm644 ../data/cocon-image.desktop $(DESTDIR)$(DATADIR)/applications/cocon-image.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-image.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-image.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-image.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-image.png; \
	done

.PHONY: all clean install
