VERSION = 1.0.1
PREFIX  = /usr/local
CC      = gcc
CFLAGS  = -O2 -g -Wall -Wextra -std=gnu11
OBJ     = build/main.o build/gfx.o build/instrument.o build/modele.o

sim_memo: $(OBJ)
	$(CC) $(LDFLAGS) $^ -o $@ -lX11

build/%.o: src/%.c $(wildcard src/*.h) | build
	$(CC) $(CFLAGS) -c $< -o $@

# Embarque dans l'executable, puis lie a chaque programme observe.
build/runtime.o: src/runtime.c src/protocole.h | build
	$(CC) $(CFLAGS) -fno-builtin -fno-pie -ftls-model=local-exec -c $< -o $@
build/main.o: build/runtime.o

build:
	mkdir -p build

install: sim_memo
	install -Dm755 sim_memo $(DESTDIR)$(PREFIX)/bin/sim_memo
	ln -sf sim_memo $(DESTDIR)$(PREFIX)/bin/sim-memo
	install -Dm644 -t $(DESTDIR)$(PREFIX)/share/doc/sim-memo/exemples exemples/*.c
	install -Dm644 -t $(DESTDIR)$(PREFIX)/share/doc/sim-memo README.md
uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/sim_memo $(DESTDIR)$(PREFIX)/bin/sim-memo
	rm -rf $(DESTDIR)$(PREFIX)/share/doc/sim-memo

deb: sim_memo
	VERSION=$(VERSION) sh outils/paquet.sh
clean:
	rm -rf build sim_memo
.PHONY: clean install uninstall deb
