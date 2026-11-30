# Makefile for cocon-logout (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-logout
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-logout

cocon-logout: cocon-logout.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-logout

install: cocon-logout
	install -Dm755 cocon-logout $(DESTDIR)$(BINDIR)/cocon-logout
	install -Dm644 ../data/cocon-logout.desktop $(DESTDIR)$(DATADIR)/applications/cocon-logout.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-logout.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-logout.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-logout.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-logout.png; \
	done

.PHONY: all clean install
