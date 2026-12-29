.NOTPARALLEL:
-include build/local.mk
CC = clang
GTK_LIBS ?= $(shell pkg-config --libs gtk+-3.0 json-c)
SYS_LIBS ?= $(shell pkg-config --libs gio-2.0 sqlite3)
CFLAGS ?= $(shell pkg-config --cflags gtk+-3.0 json-c sqlite3)
CFLAGS += -Ibuild -O2 -Wall -Wextra -Wno-unused-parameter
LDLIBS = -pthread -lm -ldl
PREFIX ?= $(HOME)/.local
# Starts the service at login, so schedules run before the window is opened.
AUTOSTART ?= $(or $(XDG_CONFIG_HOME),$(HOME)/.config)/autostart

.PHONY: build check install
build: build/bloodyd build/bloody

build/service.a: $(wildcard apps/daemon/*.blood pkg/*/*.blood) workspace.blood
	mkdir -p build
	blood build daemon --emit staticlib --emit-header build/service.h -o $@

build/desktop.a: $(wildcard apps/desktop/*.blood pkg/bots/*.blood) workspace.blood
	mkdir -p build
	blood build desktop --emit staticlib --emit-header build/desktop.h -o $@

build/bloodyd: apps/daemon/host.c apps/daemon/agent.c apps/daemon/agent.h apps/daemon/child.c apps/daemon/child.h apps/daemon/notify.c apps/daemon/notify.h apps/daemon/workspace_store.c apps/daemon/workspace_store.h build/service.a
	$(CC) $(CFLAGS) $(filter-out %.h,$^) $(SYS_LIBS) $(LDLIBS) -o $@

build/resources.c: apps/desktop/resources.xml apps/desktop/style.css $(wildcard apps/desktop/icons/*.svg apps/desktop/fonts/*.ttf)
	mkdir -p build
	glib-compile-resources --sourcedir=apps/desktop --generate-source --target=$@ $<

build/bloody: apps/desktop/gtk.c apps/desktop/imp.c apps/desktop/imp.h build/resources.c build/desktop.a
	$(CC) $(CFLAGS) $(filter-out %.h,$^) $(GTK_LIBS) $(SYS_LIBS) $(LDLIBS) -o $@

build/notifications: tests/notifications.c
	mkdir -p build
	$(CC) $(CFLAGS) $< $(SYS_LIBS) -ljson-c -o $@

build/imps: tests/imps.c apps/desktop/imp.c apps/desktop/imp.h
	mkdir -p build
	$(CC) $(CFLAGS) $< $(GTK_LIBS) -lm -o $@

check: build build/notifications build/imps
	build/imps
	blood test
	blood check
	blood lint
	python3 tests/smoke.py

install: build
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m755 build/bloody build/bloodyd $(DESTDIR)$(PREFIX)/bin/
	install -Dm644 apps/desktop/bloody.png $(DESTDIR)$(PREFIX)/share/icons/hicolor/192x192/apps/bloody.png
	# A menu or login session often lacks the shell's PATH, so keep the one that finds codex and claude.
	grep -v '^Exec=' apps/desktop/bloody.desktop > build/bloody.desktop
	printf 'Exec=env "PATH=%s" "%s"\n' \
		"$$(printf %s "$$PATH" | sed 's/%/%%/g')" "$(PREFIX)/bin/bloody" >> build/bloody.desktop
	install -Dm644 build/bloody.desktop $(DESTDIR)$(PREFIX)/share/applications/bloody.desktop
	printf '[Desktop Entry]\nType=Application\nName=Bloody background service\nExec=env "PATH=%s" "%s"\nIcon=bloody\nNoDisplay=true\n' \
		"$$(printf %s "$$PATH" | sed 's/%/%%/g')" "$(PREFIX)/bin/bloodyd" > build/bloodyd.desktop
	install -Dm644 build/bloodyd.desktop $(DESTDIR)$(AUTOSTART)/bloodyd.desktop
