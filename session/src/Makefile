# Makefile for cocon-session (see ../README.md).
#
# Copyright (C) 2026 SliTaz GNU/Linux - BSD License
# Author: Christophe Lincoln <pankso@slitaz.org>
# AI assistant: Claude (Anthropic)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra
CFLAGS  += $(shell pkg-config --cflags x11)
LIBS    := $(shell pkg-config --libs x11)
VERSION ?= dev
CFLAGS  += -DVERSION=\"$(VERSION)\"

all: cocon-session

cocon-session: cocon-session.c
	$(CC) $(CFLAGS) -o $@ $< $(LIBS)

clean:
	rm -f cocon-session

.PHONY: all clean
