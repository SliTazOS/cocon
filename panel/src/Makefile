# Makefile for lxtaz-panel (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 gio-unix-2.0 x11 alsa)
LIBS    := $(shell pkg-config --libs gtk+-3.0 gio-unix-2.0 x11 alsa) -lm

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= lxtaz-panel
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-panel

lxtaz-panel: lxtaz-panel.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-panel

install: lxtaz-panel
	install -Dm755 lxtaz-panel $(DESTDIR)$(BINDIR)/lxtaz-panel

.PHONY: all clean install
