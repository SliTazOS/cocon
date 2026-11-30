# Makefile for the Cocon session (see README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

all:

install:
	install -Dm755 cocon-session $(DESTDIR)$(BINDIR)/cocon-session
	install -Dm755 cocon-setup $(DESTDIR)$(BINDIR)/cocon-setup
	install -Dm644 data/Cocon.desktop $(DESTDIR)$(DATADIR)/xsessions/Cocon.desktop
	install -Dm644 data/cocon-panel.desktop $(DESTDIR)/etc/xdg/autostart/cocon-panel.desktop
	# one lxsession config (desktop.conf) for LXDE and Cocon
	mkdir -p $(DESTDIR)/etc/xdg/lxsession
	ln -sfn LXDE $(DESTDIR)/etc/xdg/lxsession/Cocon

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/cocon-session $(DESTDIR)$(BINDIR)/cocon-setup \
		$(DESTDIR)$(DATADIR)/xsessions/Cocon.desktop \
		$(DESTDIR)/etc/xdg/autostart/cocon-panel.desktop \
		$(DESTDIR)/etc/xdg/lxsession/Cocon

.PHONY: all install uninstall
