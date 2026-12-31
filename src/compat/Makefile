# The compatibility layer for programs from other systems, see docs/compat.md
CC ?= cc
CFLAGS ?= -O2 -g
WARN = -std=gnu11 -Wall -Wextra
RUNNER ?= /usr/bin/andesite-compat

all: andesite-compat ld-linux-x86-64.so.2

andesite-compat: andesite-compat.c
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) -o $@ $<

# No C library, no start files, and no relocations: nobody would apply them.
ld-linux-x86-64.so.2: ld-stub.c
	$(CC) $(WARN) -Os -ffreestanding -fno-stack-protector -fcf-protection=none -fno-asynchronous-unwind-tables \
		-fPIC -shared -nostdlib -DRUNNER='"$(RUNNER)"' -Wl,-e,_start,-z,noexecstack,-z,relro,-z,now,--build-id=none,-s -o $@ $<

clean:
	rm -f andesite-compat ld-linux-x86-64.so.2

.PHONY: all clean
