# Makefile for cocon-ctrl (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: OpenCode
# Reviewer: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags gtk+-3.0 gio-unix-2.0 x11 xtst)
LIBS    := $(shell pkg-config --libs gtk+-3.0 gio-unix-2.0 x11 xtst) -lpthread

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= cocon-ctrl
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-ctrl

cocon-ctrl: cocon-ctrl.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-ctrl

check:
	@bin=/tmp/cocon-ctrl-check.$$$$; \
	trap 'rm -f "$$bin"' 0 1 2 15; \
	$(CC) $(CFLAGS) -o "$$bin" ../tests/test_bottom.c $(LIBS) && "$$bin"

install: cocon-ctrl
	install -Dm755 cocon-ctrl $(DESTDIR)$(BINDIR)/cocon-ctrl
	install -Dm644 ../data/cocon-ctrl.desktop $(DESTDIR)$(DATADIR)/applications/cocon-ctrl.desktop
	install -Dm755 ../stuff/cocon-ctrl-helper $(DESTDIR)$(PREFIX)/libexec/cocon-ctrl-helper
	# internal disks: another path, outside the doas nopass rule
	ln -sf cocon-ctrl-helper $(DESTDIR)$(PREFIX)/libexec/cocon-disk-helper
	install -Dm644 ../data/cocon-ctrl-daemon.desktop $(DESTDIR)/etc/xdg/autostart/cocon-ctrl-daemon.desktop

.PHONY: all clean check install
