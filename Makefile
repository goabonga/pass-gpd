# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Chris <goabonga@pm.me>

CC      ?= cc
ifeq ($(origin CXX),default)
CXX := $(if $(findstring clang,$(CC)),clang++,g++)
endif
PKG_CONFIG ?= pkg-config
CTUI_CFLAGS = $(shell $(PKG_CONFIG) --cflags "ctui >= 0.2.0")
CTUI_LIBS = $(shell $(PKG_CONFIG) --libs "ctui >= 0.2.0")
JSON_CFLAGS = $(shell $(PKG_CONFIG) --cflags json-c)
JSON_LIBS = $(shell $(PKG_CONFIG) --libs json-c)
CPPFLAGS += -D_POSIX_C_SOURCE=200809L $(CTUI_CFLAGS) $(JSON_CFLAGS)
LDLIBS  += $(CTUI_LIBS) $(JSON_LIBS)
GCRYPT_CFLAGS = $(shell $(PKG_CONFIG) --cflags libgcrypt)
GCRYPT_LIBS = $(shell $(PKG_CONFIG) --libs libgcrypt)
CPPFLAGS += $(GCRYPT_CFLAGS)
LDLIBS  += $(GCRYPT_LIBS)
QRENCODE_CFLAGS = $(shell $(PKG_CONFIG) --cflags libqrencode)
QRENCODE_LIBS = $(shell $(PKG_CONFIG) --libs libqrencode)
CPPFLAGS += $(QRENCODE_CFLAGS)
LDLIBS += $(QRENCODE_LIBS)
GPGME_CFLAGS = $(shell $(PKG_CONFIG) --cflags gpgme gpg-error)
GPGME_LIBS = $(shell $(PKG_CONFIG) --libs gpgme gpg-error)
CPPFLAGS += $(GPGME_CFLAGS)
LDLIBS  += $(GPGME_LIBS)
GIT2_CFLAGS = $(shell $(PKG_CONFIG) --cflags libgit2)
GIT2_LIBS = $(shell $(PKG_CONFIG) --libs libgit2)
CPPFLAGS += $(GIT2_CFLAGS)
LDLIBS  += $(GIT2_LIBS)
CLIP_CFLAGS = $(shell $(PKG_CONFIG) --cflags wayland-client xcb)
CLIP_LIBS = $(shell $(PKG_CONFIG) --libs wayland-client xcb)
CPPFLAGS += $(CLIP_CFLAGS) -I$(BUILD)
LDLIBS  += $(CLIP_LIBS)
WAYLAND_SCANNER ?= $(shell $(PKG_CONFIG) --variable=wayland_scanner wayland-scanner)
WAYLAND_PROTOCOLS = $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
# The C++ runtime of the toml11 bridge, for the programs linked by $(CC).
CXXLIBS ?= -lstdc++
CFLAGS  ?= -O2
# Pass WERROR= to build with warnings only (what a package build does).
WERROR  ?= -Werror
CFLAGS  += -std=c11 -Wall -Wextra -Wpedantic $(WERROR) -Iinclude
CXXFLAGS ?= -O2
CXXFLAGS += -std=c++11 -Wall -Wextra -Wpedantic $(WERROR) -Iinclude
PREFIX  ?= /usr/local
PYTHON  ?= python3
SANITIZE ?= address,undefined
SOURCES := $(wildcard src/*.c src/*.cpp include/*.h tests/*.c)
HEADERS := $(wildcard include/*.h)
BUILD   := build

LIB_OBJ := $(BUILD)/cli.o $(BUILD)/config.o $(BUILD)/help.o $(BUILD)/ui.o \
	$(BUILD)/toml_bridge.o
LIB_OBJ += $(BUILD)/otp.o
LIB_OBJ += $(BUILD)/qr.o $(BUILD)/share.o
LIB_OBJ += $(BUILD)/store.o
LIB_OBJ += $(BUILD)/gpg.o
LIB_OBJ += $(BUILD)/git.o
LIB_OBJ += $(BUILD)/browse.o $(BUILD)/entry.o
LIB_OBJ += $(BUILD)/pinentry.o
# The data-control protocols of the Wayland clipboard, generated.
PROTOCOLS := ext-data-control-v1 wlr-data-control-unstable-v1
PROTOCOL_HEADERS := $(PROTOCOLS:%=$(BUILD)/%-client-protocol.h)
PROTOCOL_SRC := $(PROTOCOLS:%=$(BUILD)/%-protocol.c)
CLIPBOARD_OBJ := $(BUILD)/clipboard.o $(BUILD)/wayland.o $(BUILD)/x11.o \
	$(PROTOCOLS:%=$(BUILD)/%-protocol.o)
LIB_OBJ += $(CLIPBOARD_OBJ)
LIB_OBJ += $(BUILD)/vault.o
LIB_OBJ += $(BUILD)/generate.o $(BUILD)/editdlg.o
LIB_OBJ += $(BUILD)/otpdlg.o
LIB_OBJ += $(BUILD)/sharedlg.o
# What the unit tests link besides their own sources.
TEST_DEPS := src/config.c $(BUILD)/toml_bridge.o

.PHONY: all help test format format-check lint clean install uninstall

all: $(BUILD)/pass-gpd ## Build pass-gpd (default target).

$(BUILD)/pass-gpd: $(BUILD)/main.o $(LIB_OBJ)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/toml_bridge.o: src/toml_bridge.cpp include/toml_bridge.h | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

$(BUILD)/%.o: src/%.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/wayland.o: $(PROTOCOL_HEADERS)

EXT_DATA_CONTROL := $(WAYLAND_PROTOCOLS)/staging/ext-data-control/ext-data-control-v1.xml
$(BUILD)/ext-data-control-v1-client-protocol.h: $(EXT_DATA_CONTROL) | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@
$(BUILD)/ext-data-control-v1-protocol.c: $(EXT_DATA_CONTROL) | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@
$(BUILD)/wlr-data-control-unstable-v1-client-protocol.h: protocols/wlr-data-control-unstable-v1.xml | $(BUILD)
	$(WAYLAND_SCANNER) client-header $< $@
$(BUILD)/wlr-data-control-unstable-v1-protocol.c: protocols/wlr-data-control-unstable-v1.xml | $(BUILD)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD)/%-protocol.o: $(BUILD)/%-protocol.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $@

# Unit tests, built with the address and undefined behaviour sanitizers.
# Non-PIE keeps the executable outside the ASan shadow range on hardened kernels.
# Disable them with `make test SANITIZE=` where the platform rejects them.
test: $(BUILD)/test_cli $(BUILD)/test_config $(BUILD)/test_help $(BUILD)/test_otp $(BUILD)/test_qr $(BUILD)/test_share $(BUILD)/test_store $(BUILD)/test_gpg $(BUILD)/test_git $(BUILD)/test_browse $(BUILD)/test_pinentry $(BUILD)/test_clipboard $(BUILD)/test_vault $(BUILD)/cells $(BUILD)/test_generate $(BUILD)/test_editdlg $(BUILD)/test_otpdlg $(BUILD)/test_sharedlg $(BUILD)/pass-gpd ## Run the unit, interface and install tests.
	$(BUILD)/test_cli
	$(BUILD)/test_config
	$(BUILD)/test_help
	$(BUILD)/test_otp
	$(BUILD)/test_qr
	$(BUILD)/test_share
	$(BUILD)/test_store
	$(BUILD)/test_gpg
	$(BUILD)/test_git
	$(BUILD)/test_browse
	$(BUILD)/test_pinentry
	$(BUILD)/test_clipboard
	$(BUILD)/test_vault
	$(BUILD)/test_generate
	$(BUILD)/test_editdlg
	$(BUILD)/test_otpdlg
	$(BUILD)/test_sharedlg
	$(PYTHON) tests/test_ui.py $(BUILD)/pass-gpd
	sh tests/test-install.sh

$(BUILD)/test_cli: tests/test_cli.c src/cli.c $(TEST_DEPS) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_cli.c src/cli.c $(TEST_DEPS) $(LDLIBS) $(CXXLIBS)

$(BUILD)/test_config: tests/test_config.c $(TEST_DEPS) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_config.c $(TEST_DEPS) $(LDLIBS) $(CXXLIBS)

$(BUILD)/test_help: tests/test_help.c src/help.c $(TEST_DEPS) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_help.c src/help.c $(TEST_DEPS) $(LDLIBS) $(CXXLIBS)

$(BUILD)/test_otp: tests/test_otp.c src/otp.c include/otp.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_otp.c src/otp.c $(GCRYPT_LIBS)

$(BUILD)/test_qr: tests/test_qr.c src/qr.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_qr.c src/qr.c $(LDLIBS)

$(BUILD)/test_share: tests/test_share.c src/share.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_share.c src/share.c

$(BUILD)/test_store: tests/test_store.c src/store.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_store.c src/store.c $(LDLIBS)

$(BUILD)/test_gpg: tests/test_gpg.c src/gpg.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_gpg.c src/gpg.c $(LDLIBS)

$(BUILD)/test_git: tests/test_git.c src/git.c src/gpg.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_git.c src/git.c src/gpg.c $(LDLIBS)

$(BUILD)/test_browse: tests/test_browse.c src/browse.c src/entry.c src/gpg.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_browse.c src/browse.c src/entry.c src/gpg.c $(LDLIBS)

$(BUILD)/test_pinentry: tests/test_pinentry.c src/pinentry.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_pinentry.c src/pinentry.c $(LDLIBS)

CLIPBOARD_SRC := src/clipboard.c src/wayland.c src/x11.c $(PROTOCOL_SRC)
$(BUILD)/test_clipboard: tests/test_clipboard.c $(CLIPBOARD_SRC) $(PROTOCOL_HEADERS) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_clipboard.c $(CLIPBOARD_SRC) $(CLIP_LIBS)

VAULT_SRC := src/vault.c src/git.c src/store.c src/gpg.c
$(BUILD)/test_vault: tests/test_vault.c $(VAULT_SRC) $(TEST_DEPS) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_vault.c $(VAULT_SRC) $(TEST_DEPS) $(LDLIBS) $(CXXLIBS)

# The close buttons of the ctui dialogs, for the interface tests.
$(BUILD)/cells: tests/cells.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/cells.c $(LDLIBS)

$(BUILD)/test_generate: tests/test_generate.c src/generate.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_generate.c src/generate.c

$(BUILD)/test_editdlg: tests/test_editdlg.c src/editdlg.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_editdlg.c src/editdlg.c $(LDLIBS)

$(BUILD)/test_otpdlg: tests/test_otpdlg.c src/otpdlg.c src/otp.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_otpdlg.c src/otpdlg.c src/otp.c $(LDLIBS)

$(BUILD)/test_sharedlg: tests/test_sharedlg.c src/sharedlg.c src/share.c src/qr.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -g -fno-pie -no-pie $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-sanitize-recover=all) \
		$(LDFLAGS) -o $@ tests/test_sharedlg.c src/sharedlg.c src/share.c src/qr.c $(LDLIBS)

format: ## Format the sources with clang-format.
	clang-format -i $(SOURCES)

format-check: ## Check the formatting without modifying files.
	clang-format --dry-run -Werror $(SOURCES)

lint: $(PROTOCOL_HEADERS) ## Analyse the sources with clang-tidy.
	clang-tidy --quiet $(filter %.c,$(SOURCES)) -- -std=c11 -Iinclude $(CPPFLAGS)
	clang-tidy --quiet $(filter %.cpp,$(SOURCES)) -- -std=c++11 -Iinclude $(CPPFLAGS)

install: all ## Install pass-gpd and its manual page under PREFIX, honouring DESTDIR.
	install -Dm755 $(BUILD)/pass-gpd $(DESTDIR)$(PREFIX)/bin/pass-gpd
	install -Dm644 doc/pass-gpd.1 $(DESTDIR)$(PREFIX)/share/man/man1/pass-gpd.1

uninstall: ## Remove the files installed under PREFIX.
	rm -f $(DESTDIR)$(PREFIX)/bin/pass-gpd
	rm -f $(DESTDIR)$(PREFIX)/share/man/man1/pass-gpd.1

clean: ## Remove build artifacts.
	rm -rf $(BUILD)

help: ## Show the targets and the build options.
	@printf 'Usage: make [target] [VARIABLE=value ...]\n\nTargets:\n'
	@awk 'BEGIN {FS = ":.*## "} /^[a-zA-Z_-]+:.*## / {printf "  %-14s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@printf '\nOptions:\n'
	@printf '  %-14s %s\n' \
		'CC' 'C compiler (default: cc).' \
		'CXX' 'C++ compiler of the toml11 bridge (g++, or clang++ with CC=clang).' \
		'CFLAGS' 'C compiler flags (default: -O2 plus the required C11 flags).' \
		'CXXFLAGS' 'C++ compiler flags (default: -O2 plus the required C++11 flags).' \
		'CPPFLAGS' 'Preprocessor flags; the ctui and json-c flags are added.' \
		'LDFLAGS' 'Linker flags.' \
		'LDLIBS' 'Libraries; the ctui and json-c libraries are added.' \
		'WERROR' 'Flag turning warnings into errors (default: -Werror; empty keeps them warnings).' \
		'PKG_CONFIG' 'pkg-config executable (default: pkg-config).' \
		'PREFIX' 'Installation prefix (default: /usr/local).' \
		'DESTDIR' 'Installation staging directory.' \
		'PYTHON' 'Python 3 executable of the interface tests (default: python3).' \
		'SANITIZE' 'Test sanitizers (default: address,undefined; empty disables them).'
