# Makefile for cocon-player (see ../README.md).
#
# FFmpeg comes from ffmpeg-lite (decode-only, private libdir): its .pc
# files live in FFMPEG_PC and carry the rpath, so a full ffmpeg-dev
# installed next to it is never picked up.
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>

CC        ?= gcc
CFLAGS    ?= -O2 -Wall -Wextra
FFMPEG_PC ?= /usr/lib/ffmpeg-lite/pkgconfig
FFMPEG    := libavformat libavcodec libswscale libswresample libavutil
PKGS      := gtk+-3.0 alsa x11
CFLAGS    += $(shell pkg-config --cflags $(PKGS)) \
             $(shell PKG_CONFIG_PATH=$(FFMPEG_PC) pkg-config --cflags $(FFMPEG))
LIBS      := $(shell pkg-config --libs $(PKGS)) \
             $(shell PKG_CONFIG_PATH=$(FFMPEG_PC) pkg-config --libs $(FFMPEG)) -lm

PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share

GETTEXT_PACKAGE ?= cocon-player
LOCALEDIR ?= $(PREFIX)/share/locale
CFLAGS  += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

all: cocon-player

cocon-player: cocon-player.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-player

install: cocon-player
	install -Dm755 cocon-player $(DESTDIR)$(BINDIR)/cocon-player
	install -Dm644 ../data/cocon-player.desktop $(DESTDIR)$(DATADIR)/applications/cocon-player.desktop
	install -Dm644 ../data/icons/hicolor/scalable/apps/cocon-player.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cocon-player.svg
	for s in 22 24 32 48; do \
		install -Dm644 ../data/icons/hicolor/$$s\x$$s/apps/cocon-player.png $(DESTDIR)$(DATADIR)/icons/hicolor/$$s\x$$s/apps/cocon-player.png; \
	done

.PHONY: all clean install
