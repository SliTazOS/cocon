# Makefile for the Cocon session (see README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

all:
	$(MAKE) -C src

install: all
	install -Dm755 src/cocon-session $(DESTDIR)$(BINDIR)/cocon-session
	install -Dm755 cocon-setup $(DESTDIR)$(BINDIR)/cocon-setup
	install -Dm644 data/session.conf $(DESTDIR)/etc/cocon/session.conf
	install -Dm644 data/Cocon.desktop $(DESTDIR)$(DATADIR)/xsessions/Cocon.desktop
	install -Dm644 data/cocon-panel.desktop $(DESTDIR)/etc/xdg/autostart/cocon-panel.desktop

clean:
	$(MAKE) -C src clean

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/cocon-session $(DESTDIR)$(BINDIR)/cocon-setup \
		$(DESTDIR)/etc/cocon/session.conf \
		$(DESTDIR)$(DATADIR)/xsessions/Cocon.desktop \
		$(DESTDIR)/etc/xdg/autostart/cocon-panel.desktop

.PHONY: all install clean uninstall
