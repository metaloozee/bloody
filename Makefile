.NOTPARALLEL:
-include build/local.mk
CC = clang
SYS_LIBS ?= $(shell pkg-config --libs gio-2.0 json-c sqlite3)
CFLAGS ?= $(shell pkg-config --cflags gio-2.0 json-c sqlite3)
CFLAGS += -Ibuild -O2 -Wall -Wextra -Wno-unused-parameter
LDLIBS = -pthread -lm -ldl
PREFIX ?= $(HOME)/.local
# Starts the service at login, so schedules run before the window is opened.
AUTOSTART ?= $(or $(XDG_CONFIG_HOME),$(HOME)/.config)/autostart

WGPU = v29.0.1.1
WGPU_ARCH = $(shell uname -m)
WGPU_SHA256_x86_64 = 95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a
WGPU_SHA256_aarch64 = 015fcdf1dbae82e614a783cc38017e5399ae0927a889fe9b69c9b664bc61b47a
BLOOD_CC = $(CURDIR)/build/wgpu/bin/clang
export BLOOD_CC

.PHONY: build check install
build: build/bloodyd build/bloody

build/service.a: $(wildcard apps/daemon/*.blood pkg/*/*.blood) workspace.blood $(BLOOD_CC)
	mkdir -p build
	blood build daemon --emit staticlib --emit-header build/service.h -o $@

build/wgpu/lib/libwgpu_native.so:
	rm -rf build/wgpu
	mkdir -p build/wgpu
	curl -fsSL -o build/wgpu/release.zip https://github.com/gfx-rs/wgpu-native/releases/download/$(WGPU)/wgpu-linux-$(WGPU_ARCH)-release.zip
	echo "$(WGPU_SHA256_$(WGPU_ARCH))  build/wgpu/release.zip" | sha256sum --check --quiet
	unzip -q build/wgpu/release.zip -d build/wgpu
	rm build/wgpu/release.zip build/wgpu/lib/libwgpu_native.a
	touch $@

$(BLOOD_CC): build/wgpu/lib/libwgpu_native.so Makefile
	mkdir -p $(@D)
	printf '%s\n' '#!/bin/sh' 'exec $(CC) -DUI_LINUX_HAS_WGPU=1 -I"$(CURDIR)/build/wgpu/include" $(shell pkg-config --cflags gio-2.0) -L"$(CURDIR)/build/wgpu/lib" -Wl,-rpath,"\$$ORIGIN/../lib/bloody:$(CURDIR)/build/wgpu/lib" "$$@"' > $@
	chmod +x $@
	ln -sfn "$$(dirname "$$($(CC) -print-resource-dir)")" build/wgpu/lib/clang

build/bloody: $(wildcard apps/desktop/*.blood apps/desktop/*.c apps/desktop/icons/*.svg apps/desktop/fonts/*.ttf pkg/bots/*.blood) workspace.blood package.lock $(BLOOD_CC)
	mkdir -p build
	blood build desktop.main -o $@

build/bloodyd: apps/daemon/host.c apps/daemon/agent.c apps/daemon/agent.h apps/daemon/child.c apps/daemon/child.h apps/daemon/notify.c apps/daemon/notify.h apps/daemon/servers.c apps/daemon/servers.h apps/daemon/workspace_store.c apps/daemon/workspace_store.h build/service.a
	$(CC) $(CFLAGS) $(filter-out %.h,$^) $(SYS_LIBS) $(LDLIBS) -o $@

build/notifications: tests/notifications.c
	mkdir -p build
	$(CC) $(CFLAGS) $< $(SYS_LIBS) -ljson-c -o $@

build/stand-in: $(wildcard tests/*.blood pkg/bots/*.blood) workspace.blood $(BLOOD_CC)
	mkdir -p build
	blood build e2e.stand_in.main -o $@

check: build build/notifications build/stand-in
	blood test
	blood check
	blood lint

install: build
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m755 build/bloody build/bloodyd $(DESTDIR)$(PREFIX)/bin/
	install -Dm755 build/wgpu/lib/libwgpu_native.so $(DESTDIR)$(PREFIX)/lib/bloody/libwgpu_native.so
	install -Dm644 apps/desktop/bloody.png $(DESTDIR)$(PREFIX)/share/icons/hicolor/192x192/apps/bloody.png
	# A menu or login session often lacks the shell's PATH, so keep the one that finds codex and claude.
	grep -v '^Exec=' apps/desktop/bloody.desktop > build/bloody.desktop
	printf 'Exec=env "PATH=%s" "%s"\n' \
		"$$(printf %s "$$PATH" | sed 's/%/%%/g')" "$(PREFIX)/bin/bloody" >> build/bloody.desktop
	install -Dm644 build/bloody.desktop $(DESTDIR)$(PREFIX)/share/applications/bloody.desktop
	printf '[Desktop Entry]\nType=Application\nName=Bloody background service\nExec=env "PATH=%s" "%s"\nIcon=bloody\nNoDisplay=true\n' \
		"$$(printf %s "$$PATH" | sed 's/%/%%/g')" "$(PREFIX)/bin/bloodyd" > build/bloodyd.desktop
	install -Dm644 build/bloodyd.desktop $(DESTDIR)$(AUTOSTART)/bloodyd.desktop
