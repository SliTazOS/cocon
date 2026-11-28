# Makefile for lxtaz-edit (see ../README.md).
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

GETTEXT_PACKAGE ?= lxtaz-edit
LOCALEDIR ?= $(PREFIX)/share/locale
PKGDATADIR ?= $(DATADIR)/lxtaz-edit
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\" \
           -DPKGDATADIR=\"$(PKGDATADIR)\"

all: lxtaz-edit

lxtaz-edit: lxtaz-edit.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-edit

install: lxtaz-edit
	install -Dm755 lxtaz-edit $(DESTDIR)$(BINDIR)/lxtaz-edit
	install -d $(DESTDIR)$(PKGDATADIR)/syntax
	install -m644 ../data/syntax/*.nanorc $(DESTDIR)$(PKGDATADIR)/syntax/
	install -d $(DESTDIR)$(PKGDATADIR)/tools
	install -m755 ../data/tools/* $(DESTDIR)$(PKGDATADIR)/tools/

.PHONY: all clean install
