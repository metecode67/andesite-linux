# Static, because it runs in the initramfs.
CFLAGS ?= -O2 -g
PREFIX ?= /usr

andesite-splash: splash.c stb_image.h stb_truetype.h assets/background.jpg assets/logo.png assets/font.ttf
	$(CC) -std=gnu11 -Wall -Wextra -DASSETS='"assets"' $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -static -o $@ splash.c -lm

install: andesite-splash
	install -Dm 755 andesite-splash $(DESTDIR)$(PREFIX)/bin/andesite-splash

clean:
	rm -f andesite-splash

.PHONY: install clean
