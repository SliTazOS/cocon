# Makefile for lxtaz-su (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0)
LIBS    := $(shell pkg-config --libs gtk+-3.0) -lutil

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin

GETTEXT_PACKAGE ?= lxtaz-su
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: lxtaz-su

lxtaz-su: lxtaz-su.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f lxtaz-su

install: lxtaz-su
	install -Dm755 lxtaz-su $(DESTDIR)$(BINDIR)/lxtaz-su

.PHONY: all clean install
