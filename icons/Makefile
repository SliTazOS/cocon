# Makefile for lxtaz-icons (see README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License

PREFIX  ?= /usr
ICONDIR ?= $(PREFIX)/share/icons/hicolor/scalable/apps

all:

install:
	install -m 0755 -d $(DESTDIR)$(ICONDIR)
	install -m 0644 scalable/*.svg $(DESTDIR)$(ICONDIR)

.PHONY: all install
