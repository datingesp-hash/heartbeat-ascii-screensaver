CC      ?= cc
CFLAGS  ?= -O2 -Wall -Wextra -Wno-unused-parameter
PKGS     = wayland-client wayland-egl egl glesv2 freetype2 fontconfig libpng
CFLAGS  += $(shell pkg-config --cflags $(PKGS)) -Ibuild
LDLIBS   = $(shell pkg-config --libs $(PKGS)) -lm
PREFIX  ?= $(HOME)/.local

PROTOS   = wlr-layer-shell-unstable-v1 xdg-output-unstable-v1 xdg-shell ext-idle-notify-v1
PSRC     = $(PROTOS:%=build/%-protocol.c)
PHDR     = $(PROTOS:%=build/%-client-protocol.h)

latido: latido.c build/vessels.h $(PSRC) $(PHDR)
	$(CC) $(CFLAGS) -o $@ latido.c $(PSRC) $(LDLIBS)

build/%-protocol.c: protocol/%.xml
	@mkdir -p build
	wayland-scanner private-code $< $@

build/%-client-protocol.h: protocol/%.xml
	@mkdir -p build
	wayland-scanner client-header $< $@

build/vessels.h: tools/vessels.py
	@mkdir -p build
	python3 tools/vessels.py | sed 's/\\/\\\\/g; s/"/\\"/g; s/^/"/; s/$$/\\n"/' | { echo "#define VESSELS_GLSL \\"; sed 's/$$/ \\/'; echo; } > $@

install: latido
	install -Dm755 latido $(PREFIX)/bin/latido
	install -Dm644 assets/heart.png $(PREFIX)/share/latido/heart.png

clean:
	rm -rf build latido

.PHONY: install clean
