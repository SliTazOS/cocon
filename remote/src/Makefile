# Makefile for cocon-remote (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-remote
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-remote

cocon-remote: cocon-remote.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-remote

install: cocon-remote
	install -Dm755 cocon-remote $(DESTDIR)$(BINDIR)/cocon-remote
	install -Dm644 ../data/cocon-remote.desktop $(DESTDIR)$(DATADIR)/applications/cocon-remote.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-remote.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-remote.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-remote.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-remote.png; \
	done

.PHONY: all clean install
