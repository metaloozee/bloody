.NOTPARALLEL:
-include build/local.mk
CC = clang
GTK_LIBS ?= $(shell pkg-config --libs gtk+-3.0 json-c)
SYS_LIBS ?= $(shell pkg-config --libs glib-2.0 sqlite3)
CFLAGS ?= $(shell pkg-config --cflags gtk+-3.0 json-c sqlite3)
CFLAGS += -Ibuild -O2 -Wall -Wextra -Wno-unused-parameter
LDLIBS = -pthread -lm -ldl
PREFIX ?= $(HOME)/.local

.PHONY: build check install
build: build/bloodyd build/bloody

build/service.a: $(wildcard apps/daemon/*.blood pkg/*/*.blood) workspace.blood
	mkdir -p build
	blood build daemon --emit staticlib --emit-header build/service.h -o $@

build/desktop.a: $(wildcard apps/desktop/*.blood pkg/bots/*.blood) workspace.blood
	mkdir -p build
	blood build desktop --emit staticlib --emit-header build/desktop.h -o $@

build/bloodyd: apps/daemon/host.c apps/daemon/workspace_store.c apps/daemon/workspace_store.h build/service.a
	$(CC) $(CFLAGS) $(filter-out %.h,$^) $(SYS_LIBS) $(LDLIBS) -o $@

build/resources.c: apps/desktop/resources.xml apps/desktop/style.css apps/desktop/faces.png apps/desktop/bloody-send-symbolic.svg
	mkdir -p build
	glib-compile-resources --sourcedir=apps/desktop --generate-source --target=$@ $<

build/bloody: apps/desktop/gtk.c build/resources.c build/desktop.a
	$(CC) $(CFLAGS) $^ $(GTK_LIBS) $(SYS_LIBS) $(LDLIBS) -o $@

check: build
	blood test
	blood check
	blood lint
	python3 tests/smoke.py

install: build
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m755 build/bloody build/bloodyd $(DESTDIR)$(PREFIX)/bin/
