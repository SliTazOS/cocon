# Makefile for cocon-mon (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-mon
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-mon

cocon-mon: cocon-mon.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-mon

install: cocon-mon
	install -Dm755 cocon-mon $(DESTDIR)$(BINDIR)/cocon-mon
	install -Dm644 ../data/cocon-mon.desktop $(DESTDIR)$(DATADIR)/applications/cocon-mon.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-mon.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-mon.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-mon.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-mon.png; \
	done

.PHONY: all clean install
