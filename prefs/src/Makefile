# Makefile for lxtaz-prefs (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-prefs
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-prefs

lxtaz-prefs: lxtaz-prefs.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-prefs

install: lxtaz-prefs
	install -Dm755 lxtaz-prefs $(DESTDIR)$(BINDIR)/lxtaz-prefs
	install -Dm644 ../data/lxtaz-prefs.desktop $(DESTDIR)$(DATADIR)/applications/lxtaz-prefs.desktop
	install -Dm644 ../data/lxtaz-prefs-apply.desktop $(DESTDIR)/etc/xdg/autostart/lxtaz-prefs-apply.desktop

.PHONY: all clean install
