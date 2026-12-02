NAME     = heartbeat-ascii-screensaver
CC      ?= cc
CFLAGS  ?= -O2 -Wall -Wextra -Wno-unused-parameter
PKGS     = wayland-client wayland-egl egl glesv2 freetype2 fontconfig libpng xkbcommon
CFLAGS  += $(shell pkg-config --cflags $(PKGS)) -Ibuild
LDLIBS   = $(shell pkg-config --libs $(PKGS)) -lm -lpthread
PREFIX  ?= $(HOME)/.local

PROTOS   = wlr-layer-shell-unstable-v1 xdg-output-unstable-v1 xdg-shell ext-idle-notify-v1 ext-session-lock-v1
PSRC     = $(PROTOS:%=build/%-protocol.c)
PHDR     = $(PROTOS:%=build/%-client-protocol.h)

$(NAME): $(NAME).c build/scene.h $(PSRC) $(PHDR)
	$(CC) $(CFLAGS) -o $@ $(NAME).c $(PSRC) $(LDLIBS)

build/%-protocol.c: protocol/%.xml
	@mkdir -p build
	wayland-scanner private-code $< $@

build/%-client-protocol.h: protocol/%.xml
	@mkdir -p build
	wayland-scanner client-header $< $@

build/scene.h: shaders/scene.glsl tools/vessels.py tools/embed.py
	@mkdir -p build
	python3 tools/embed.py > $@

# The heart drawing is not part of the repository: put yours in assets/heart.png before installing.
install: $(NAME)
	install -Dm755 $(NAME) $(PREFIX)/bin/$(NAME)
	if [ -f assets/heart.png ]; then install -Dm644 assets/heart.png $(PREFIX)/share/$(NAME)/heart.png; fi

clean:
	rm -rf build $(NAME) latido

.PHONY: install clean
