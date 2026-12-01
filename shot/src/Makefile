# Makefile for cocon-shot (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-shot
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-shot

cocon-shot: cocon-shot.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-shot

install: cocon-shot
	install -Dm755 cocon-shot $(DESTDIR)$(BINDIR)/cocon-shot
	install -Dm644 ../data/cocon-shot.desktop $(DESTDIR)$(DATADIR)/applications/cocon-shot.desktop
	for i in cocon-shot cocon-shot-screen cocon-shot-window cocon-shot-area; do \
		install -Dm644 ../data/icons/hicolor/scalable/apps/$$i.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/$$i.svg; \
	done
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-shot.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-shot.png; \
	done

.PHONY: all clean install
