CC         ?= gcc
PREFIX     ?= /usr/local
BINDIR     ?= $(PREFIX)/bin
DATADIR    ?= $(PREFIX)/share
SYSCONFDIR ?= /etc

WL_PROTO   := $(shell pkg-config --variable=pkgdatadir wayland-protocols)
PKGS       := wayland-client wayland-cursor xkbcommon
PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS))
PKG_LIBS   := $(shell pkg-config --libs $(PKGS)) -lm

CFLAGS     ?= -O3 -pipe
ALL_CFLAGS := -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter -Isrc -Ibuild/proto $(PKG_CFLAGS) $(CFLAGS)
ASAN_FLAGS := -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter -O1 -g -fsanitize=address,undefined -Isrc -Ibuild/proto $(PKG_CFLAGS)
LDFLAGS    ?=

PROTO_DIR := build/proto
PROTOS := \
	$(PROTO_DIR)/xdg-shell-client-protocol.c \
	$(PROTO_DIR)/xdg-decoration-unstable-v1-client-protocol.c \
	$(PROTO_DIR)/viewporter-client-protocol.c \
	$(PROTO_DIR)/fractional-scale-v1-client-protocol.c \
	$(PROTO_DIR)/tablet-unstable-v2-client-protocol.c \
	$(PROTO_DIR)/cursor-shape-v1-client-protocol.c

PROTO_HDRS := $(PROTOS:.c=.h)

CORE_SRCS  := src/rules.c src/config.c src/dl.c src/tor.c src/ytdlp.c src/ipc.c src/picker.c src/font.c src/ui.c
APP_SRCS   := $(CORE_SRCS) src/wl.c src/main.c
OBJ_DIR    := build/obj
APP_OBJS   := $(APP_SRCS:%.c=$(OBJ_DIR)/%.o) $(PROTOS:%.c=$(OBJ_DIR)/%.o)
CORE_OBJS  := $(CORE_SRCS:%.c=$(OBJ_DIR)/%.o)
TEST_LIBS  := -lm

.PHONY: all test proptest test-asan clean install uninstall

all: kdown

$(PROTO_DIR)/xdg-shell-client-protocol.h: $(WL_PROTO)/stable/xdg-shell/xdg-shell.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner client-header $< $@

$(PROTO_DIR)/xdg-shell-client-protocol.c: $(WL_PROTO)/stable/xdg-shell/xdg-shell.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner private-code $< $@

$(PROTO_DIR)/xdg-decoration-unstable-v1-client-protocol.h: $(WL_PROTO)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner client-header $< $@

$(PROTO_DIR)/xdg-decoration-unstable-v1-client-protocol.c: $(WL_PROTO)/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner private-code $< $@

$(PROTO_DIR)/viewporter-client-protocol.h: $(WL_PROTO)/stable/viewporter/viewporter.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner client-header $< $@

$(PROTO_DIR)/viewporter-client-protocol.c: $(WL_PROTO)/stable/viewporter/viewporter.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner private-code $< $@

$(PROTO_DIR)/fractional-scale-v1-client-protocol.h: $(WL_PROTO)/staging/fractional-scale/fractional-scale-v1.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner client-header $< $@

$(PROTO_DIR)/fractional-scale-v1-client-protocol.c: $(WL_PROTO)/staging/fractional-scale/fractional-scale-v1.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner private-code $< $@

$(PROTO_DIR)/tablet-unstable-v2-client-protocol.h: $(WL_PROTO)/unstable/tablet/tablet-unstable-v2.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner client-header $< $@

$(PROTO_DIR)/tablet-unstable-v2-client-protocol.c: $(WL_PROTO)/unstable/tablet/tablet-unstable-v2.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner private-code $< $@

$(PROTO_DIR)/cursor-shape-v1-client-protocol.h: $(WL_PROTO)/staging/cursor-shape/cursor-shape-v1.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner client-header $< $@

$(PROTO_DIR)/cursor-shape-v1-client-protocol.c: $(WL_PROTO)/staging/cursor-shape/cursor-shape-v1.xml
	@mkdir -p $(PROTO_DIR)
	wayland-scanner private-code $< $@

$(OBJ_DIR)/%.o: %.c $(PROTO_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

kdown: $(APP_OBJS)
	$(CC) $(APP_OBJS) $(LDFLAGS) $(PKG_LIBS) -o $@

build/test_kdown: tests/test_kdown.c $(CORE_OBJS)
	@mkdir -p build
	$(CC) $(ALL_CFLAGS) tests/test_kdown.c $(CORE_OBJS) $(LDFLAGS) $(TEST_LIBS) -o $@

build/test_props: tests/test_props.c $(CORE_OBJS)
	@mkdir -p build
	$(CC) $(ALL_CFLAGS) tests/test_props.c $(CORE_OBJS) $(LDFLAGS) $(TEST_LIBS) -o $@

test: build/test_kdown build/test_props
	./build/test_kdown
	./build/test_props

proptest: build/test_props
	./build/test_props

test-asan:
	@mkdir -p build
	$(CC) $(ASAN_FLAGS) tests/test_kdown.c $(CORE_SRCS) $(TEST_LIBS) -o build/test_kdown_asan
	$(CC) $(ASAN_FLAGS) tests/test_props.c $(CORE_SRCS) $(TEST_LIBS) -o build/test_props_asan
	./build/test_kdown_asan
	./build/test_props_asan

install: kdown
	install -Dm755 kdown $(DESTDIR)$(BINDIR)/kdown
	ln -sf kdown $(DESTDIR)$(BINDIR)/kdown-native-host
	install -Dm644 assets/kdown.desktop $(DESTDIR)$(DATADIR)/applications/kdown.desktop
	install -Dm644 assets/kdown.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/kdown.svg
	install -Dm644 assets/config.toml $(DESTDIR)$(SYSCONFDIR)/kdown/config.toml

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/kdown \
	      $(DESTDIR)$(BINDIR)/kdown-native-host \
	      $(DESTDIR)$(DATADIR)/applications/kdown.desktop \
	      $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/kdown.svg \
	      $(DESTDIR)$(SYSCONFDIR)/kdown/config.toml

clean:
	rm -rf build kdown
