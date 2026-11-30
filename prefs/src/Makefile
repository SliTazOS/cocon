# Makefile for cocon-prefs (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 x11)
LIBS    := $(shell pkg-config --libs gtk+-3.0 x11) -lm

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= cocon-prefs
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-prefs

cocon-prefs: cocon-prefs.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-prefs

install: cocon-prefs
	install -Dm755 cocon-prefs $(DESTDIR)$(BINDIR)/cocon-prefs
	install -Dm644 ../data/cocon-prefs.desktop $(DESTDIR)$(DATADIR)/applications/cocon-prefs.desktop
	install -Dm644 ../data/cocon-prefs-apply.desktop $(DESTDIR)/etc/xdg/autostart/cocon-prefs-apply.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-prefs.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-prefs.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-prefs.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-prefs.png; \
	done

.PHONY: all clean install
