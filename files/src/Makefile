# Makefile for cocon-files (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 gio-unix-2.0 x11)
LIBS    := $(shell pkg-config --libs gtk+-3.0 gio-unix-2.0 x11) -lm

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
VERSION ?= dev

GETTEXT_PACKAGE ?= cocon-files
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\" \
           -DVERSION=\"$(VERSION)\" -DWALLDIR=\"$(DATADIR)/cocon/wallpapers\"

all: cocon-files

cocon-files: cocon-files.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-files

install: cocon-files
	install -Dm755 cocon-files $(DESTDIR)$(BINDIR)/cocon-files
	install -Dm644 ../data/cocon-files.desktop $(DESTDIR)$(DATADIR)/applications/cocon-files.desktop
	install -Dm644 ../data/cocon-files-desktop.desktop $(DESTDIR)/etc/xdg/autostart/cocon-files-desktop.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-files.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-files.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-files.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-files.png; \
	done

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/cocon-files \
		$(DESTDIR)$(DATADIR)/applications/cocon-files.desktop \
		$(DESTDIR)/etc/xdg/autostart/cocon-files-desktop.desktop \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-files.svg \
		$(DESTDIR)$(LOCALEDIR)/*/LC_MESSAGES/cocon-files.mo
	for s in 22 24 32 48; do \
		rm -f $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-files.png; \
	done

.PHONY: all clean install uninstall
