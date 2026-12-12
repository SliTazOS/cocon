# Makefile for cocon-dm (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 x11)
LIBS    := $(shell pkg-config --libs gtk+-3.0 x11) -lcrypt

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin

GETTEXT_PACKAGE ?= cocon-dm
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-dm

cocon-dm: cocon-dm.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-dm

install: cocon-dm
	install -Dm755 cocon-dm $(DESTDIR)$(BINDIR)/cocon-dm
	install -Dm644 ../data/dm.conf $(DESTDIR)/etc/cocon/dm.conf
	install -Dm755 ../stuff/cocon-dm.init $(DESTDIR)/etc/init.d/cocon-dm

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/cocon-dm $(DESTDIR)/etc/init.d/cocon-dm

.PHONY: all clean install uninstall
