# quarry. Needs libzstd (with its static library unless STATIC is empty) and kernel headers.
VERSION = 1.0
STATIC ?= -static
CC ?= cc
CFLAGS ?= -O2 -g
PREFIX ?= /usr
O ?= .
W = -std=c11 -Wall -Wextra -Wshadow -Wpointer-arith -Wstrict-prototypes
CPP = -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -DQUARRY_VERSION='"$(VERSION)"' $(CPPFLAGS)
SRC = main.c util.c fs.c version.c package.c archive.c sig.c repo.c foreign.c db.c resolve.c transaction.c \
      vendor/monocypher.c vendor/monocypher-ed25519.c
OBJ = $(SRC:%.c=$(O)/%.o)

$(O)/quarry: $(OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) $(STATIC) -o $@ $(OBJ) -lzstd

$(O)/%.o: %.c quarry.h Makefile
	@mkdir -p $(@D)
	$(CC) $(CPP) $(W) $(CFLAGS) -c -o $@ $<

install: $(O)/quarry
	install -Dm755 $(O)/quarry $(DESTDIR)$(PREFIX)/bin/quarry
	install -Dm644 quarry.8 $(DESTDIR)$(PREFIX)/share/man/man8/quarry.8

clean:
	rm -f $(OBJ) $(O)/quarry

.PHONY: install clean
