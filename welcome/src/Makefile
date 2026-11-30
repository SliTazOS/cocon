# Makefile for cocon-welcome (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-welcome
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-welcome

cocon-welcome: cocon-welcome.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-welcome

install: cocon-welcome
	install -Dm755 cocon-welcome $(DESTDIR)$(BINDIR)/cocon-welcome
	install -Dm644 ../data/cocon-welcome.desktop $(DESTDIR)$(DATADIR)/applications/cocon-welcome.desktop
	install -Dm644 ../data/cocon-welcome-autostart.desktop $(DESTDIR)/etc/xdg/autostart/cocon-welcome.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-welcome.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-welcome.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-welcome.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-welcome.png; \
	done

.PHONY: all clean install
