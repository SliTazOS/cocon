# Makefile for cocon-panel (see ../README.md).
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

GETTEXT_PACKAGE ?= cocon-panel
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-panel

cocon-panel: cocon-panel.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-panel

check:
	@bin=/tmp/cocon-panel-check.$$$$; \
	trap 'rm -f "$$bin"' 0 1 2 15; \
	$(CC) $(CFLAGS) -o "$$bin" ../tests/test_bottom.c $(LIBS) && "$$bin"

install: cocon-panel
	install -Dm755 cocon-panel $(DESTDIR)$(BINDIR)/cocon-panel

.PHONY: all clean check install
