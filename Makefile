# Vigil — tiny Linux home-server watchdog. Needs only a C11 compiler + make.

CC      ?= cc
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin
CONFDIR ?= /etc/vigil
UNITDIR ?= /etc/systemd/system

WARN    := -Wall -Wextra -Werror -Wpedantic -Wshadow -Wformat=2 -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla -Wcast-qual -Wundef
STD     := -std=c11 -D_POSIX_C_SOURCE=200809L
HARDEN  := -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE
CFLAGS  ?= -O2
LDHARD  := -pie -Wl,-z,relro,-z,now

SRC_LIB := $(filter-out src/main.c,$(wildcard src/*.c))
SRC_TST := $(wildcard tests/*.c)
HDRS    := $(wildcard src/*.h) $(wildcard tests/*.h)

SAN     := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all

.PHONY: all debug test install uninstall clean

all: vigil

vigil: $(SRC_LIB) src/main.c $(HDRS)
	$(CC) $(STD) $(WARN) $(HARDEN) $(CFLAGS) -o $@ $(SRC_LIB) src/main.c $(LDHARD) $(LDFLAGS) -lm
	@strip $@ 2>/dev/null || true

debug: $(SRC_LIB) src/main.c $(HDRS)
	$(CC) $(STD) $(WARN) $(SAN) -o vigil-debug $(SRC_LIB) src/main.c -lm

vigil-test: $(SRC_LIB) $(SRC_TST) $(HDRS)
	$(CC) $(STD) $(WARN) $(SAN) -Isrc -o $@ $(SRC_LIB) $(SRC_TST) -lm

test: vigil-test
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 ./vigil-test

install: vigil
	install -d $(DESTDIR)$(BINDIR) $(DESTDIR)$(CONFDIR) $(DESTDIR)$(UNITDIR)
	install -m 0755 vigil $(DESTDIR)$(BINDIR)/vigil
	install -m 0644 deploy/vigil.service $(DESTDIR)$(UNITDIR)/vigil.service
	@echo "Installed. Next: vigil init -o $(CONFDIR)/vigil.conf && systemctl enable --now vigil"

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/vigil $(DESTDIR)$(UNITDIR)/vigil.service

clean:
	rm -f vigil vigil-debug vigil-test
