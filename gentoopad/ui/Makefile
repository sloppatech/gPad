PREFIX  ?= /usr
DATADIR ?= $(PREFIX)/share/gentoopad-ui
PKGS     = cairo pangocairo fontconfig
WLPKGS   = $(PKGS) wayland-client xkbcommon
CFLAGS  ?= -O2 -g -Wall -Wextra
CPPFLAGS += -Ibuild -DUI_DATADIR='"$(DATADIR)"'
SCANNER ?= wayland-scanner
XDG      = $(shell pkg-config --variable=pkgdatadir wayland-protocols 2>/dev/null)/stable/xdg-shell/xdg-shell.xml

# the Wayland protocols, vendored in protocol/ (xdg-shell: layer-shell's popups;
# input-method-v2 from wlroots 0.20.2, text-input-v3 from wayland-protocols)
PROTOS   = wlr-layer-shell-unstable-v1 wlr-foreign-toplevel-management-unstable-v1 virtual-keyboard-unstable-v1 \
           input-method-unstable-v2 text-input-unstable-v3
PHDRS    = $(PROTOS:%=build/%-client-protocol.h)
POBJS    = $(PROTOS:%=build/%-protocol.o) build/xdg-shell-protocol.o

all: preview gentoopad-ui gentoopad-files gentoopad-panel

preview: build/preview.o build/draw.o build/kbd.o
	$(CC) $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs $(PKGS)) -lm

gentoopad-ui: build/main.o build/draw.o build/kbd.o build/status.o $(POBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs $(WLPKGS)) -lm

bench: build/bench.o build/draw.o build/kbd.o
	$(CC) $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs $(PKGS)) -lm

gentoopad-panel: build/gentoopad-panel.o build/pwr.o build/sys.o build/net.o build/panel.o build/draw.o build/xdg-shell-protocol.o build/text-input-unstable-v3-protocol.o
	$(CC) $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs $(WLPKGS)) -lm

gentoopad-files: build/files.o build/panel.o build/draw.o build/xdg-shell-protocol.o build/text-input-unstable-v3-protocol.o
	$(CC) $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs $(WLPKGS)) -lm

build/%.o: src/%.c src/draw.h src/status.h src/kbd.h $(PHDRS) build/xdg-shell-client-protocol.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(shell pkg-config --cflags $(WLPKGS)) -c -o $@ $<

build/%-client-protocol.h: protocol/%.xml
	@mkdir -p build
	$(SCANNER) client-header $< $@
build/%-protocol.c: protocol/%.xml
	@mkdir -p build
	$(SCANNER) private-code $< $@
build/xdg-shell-protocol.c:
	@mkdir -p build
	$(SCANNER) private-code $(XDG) $@
build/xdg-shell-client-protocol.h:
	@mkdir -p build
	$(SCANNER) client-header $(XDG) $@
build/%-protocol.o: build/%-protocol.c
	$(CC) $(CFLAGS) $(shell pkg-config --cflags wayland-client) -c -o $@ $<

install: gentoopad-ui gentoopad-files gentoopad-panel
	install -Dm755 gentoopad-ui $(DESTDIR)$(PREFIX)/bin/gentoopad-ui
	install -Dm755 gentoopad-files $(DESTDIR)$(PREFIX)/bin/gentoopad-files
	install -Dm755 gentoopad-panel $(DESTDIR)$(PREFIX)/bin/gentoopad-panel
	install -Dm644 session/open.conf $(DESTDIR)/etc/gentoopad/open.conf
	install -Dm644 session/zsh/zshrc $(DESTDIR)$(DATADIR)/zshrc
	install -Dm644 fonts/Antonio-VF.ttf $(DESTDIR)$(DATADIR)/fonts/Antonio-VF.ttf
	install -Dm644 fonts/OFL-Antonio.txt $(DESTDIR)$(DATADIR)/fonts/OFL-Antonio.txt
	install -Dm644 assets/emblem.png $(DESTDIR)$(DATADIR)/assets/emblem.png
	install -Dm755 scripts/ui-power $(DESTDIR)$(DATADIR)/ui-power
	install -Dm755 scripts/ui-wifi $(DESTDIR)$(DATADIR)/ui-wifi
	# the font for labwc's theme too: where fontconfig looks
	install -d $(DESTDIR)$(PREFIX)/share/fonts/gentoopad
	ln -sf $(DATADIR)/fonts/Antonio-VF.ttf $(DESTDIR)$(PREFIX)/share/fonts/gentoopad/Antonio-VF.ttf
	# the labwc session
	install -Dm644 session/labwc/rc.xml $(DESTDIR)/etc/xdg/gentoopad-labwc/rc.xml
	install -Dm644 session/labwc/menu.xml $(DESTDIR)/etc/xdg/gentoopad-labwc/menu.xml
	install -Dm644 session/labwc/autostart $(DESTDIR)/etc/xdg/gentoopad-labwc/autostart
	install -Dm644 session/labwc/environment $(DESTDIR)/etc/xdg/gentoopad-labwc/environment
	install -Dm644 session/theme/GentooPad/openbox-3/themerc $(DESTDIR)$(PREFIX)/share/themes/GentooPad/openbox-3/themerc
	install -Dm755 session/desktop-wayland $(DESTDIR)$(PREFIX)/bin/desktop-wayland
	# the terminal's look: the system default (a user's own foot.ini wins)
	install -Dm644 session/foot/foot.ini $(DESTDIR)/etc/xdg/foot/foot.ini

clean:
	rm -rf build preview bench gentoopad-ui gentoopad-files gentoopad-panel

.PHONY: all install clean
.PRECIOUS: build/%-protocol.c build/%-client-protocol.h
