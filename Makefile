CC         ?= gcc
PREFIX     ?= /usr/local
BINDIR     ?= $(PREFIX)/bin
DATADIR    ?= $(PREFIX)/share
SYSCONFDIR ?= /etc
KBIT_DIR   ?= ../kbit

ifneq ($(wildcard $(KBIT_DIR)/libkbit.a),)
KBIT_CFLAGS    := -I$(KBIT_DIR)/include
KBIT_LIB       := $(KBIT_DIR)/libkbit.a
KBIT_APP_LIBS  := $(KBIT_LIB) $(shell pkg-config --libs wayland-client wayland-cursor xkbcommon) -lm
KBIT_TEST_LIBS := $(KBIT_LIB) -lm
else
KBIT_CFLAGS    := $(shell pkg-config --cflags kbit)
KBIT_LIB       :=
KBIT_APP_LIBS  := $(shell pkg-config --libs kbit)
KBIT_TEST_LIBS := $(shell pkg-config --libs-only-L kbit) -lkbit -lm
endif

CFLAGS     ?= -O3 -pipe
SECTION_CF := -ffunction-sections -fdata-sections
SECTION_LD := -Wl,--gc-sections
ALL_CFLAGS := -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(SECTION_CF) -Isrc $(KBIT_CFLAGS) $(CFLAGS)
ASAN_FLAGS := -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wno-unused-parameter $(SECTION_CF) -O1 -g -fsanitize=address,undefined -Isrc $(KBIT_CFLAGS)
LDFLAGS    ?=

CORE_SRCS  := src/rules.c src/config.c src/dl.c src/tor.c src/ytdlp.c src/ipc.c src/ui.c
APP_SRCS   := $(CORE_SRCS) src/main.c
OBJ_DIR    := build/obj
APP_OBJS   := $(APP_SRCS:%.c=$(OBJ_DIR)/%.o)
CORE_OBJS  := $(CORE_SRCS:%.c=$(OBJ_DIR)/%.o)

.PHONY: all test proptest test-asan clean install uninstall

all: kdown

$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

kdown: $(APP_OBJS) $(KBIT_LIB)
	$(CC) $(APP_OBJS) $(LDFLAGS) $(SECTION_LD) $(KBIT_APP_LIBS) -o $@

build/test_kdown: tests/test_kdown.c $(CORE_OBJS) $(KBIT_LIB)
	@mkdir -p build
	$(CC) $(ALL_CFLAGS) tests/test_kdown.c $(CORE_OBJS) $(LDFLAGS) $(SECTION_LD) $(KBIT_TEST_LIBS) -o $@

build/test_props: tests/test_props.c $(CORE_OBJS) $(KBIT_LIB)
	@mkdir -p build
	$(CC) $(ALL_CFLAGS) tests/test_props.c $(CORE_OBJS) $(LDFLAGS) $(SECTION_LD) $(KBIT_TEST_LIBS) -o $@

test: build/test_kdown build/test_props
	./build/test_kdown
	./build/test_props

proptest: build/test_props
	./build/test_props

test-asan: $(KBIT_LIB)
	@mkdir -p build
	$(CC) $(ASAN_FLAGS) tests/test_kdown.c $(CORE_SRCS) $(SECTION_LD) $(KBIT_TEST_LIBS) -o build/test_kdown_asan
	$(CC) $(ASAN_FLAGS) tests/test_props.c $(CORE_SRCS) $(SECTION_LD) $(KBIT_TEST_LIBS) -o build/test_props_asan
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
