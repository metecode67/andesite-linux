# Static, because it runs in the initramfs.
CFLAGS ?= -O2 -g
PREFIX ?= /usr

andesite-splash: splash.c stb_image.h stb_truetype.h assets/background.jpg assets/logo.png assets/font.ttf
	$(CC) -std=gnu11 -Wall -Wextra -DASSETS='"assets"' $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -static -o $@ splash.c -lm

install: andesite-splash
	install -Dm 755 andesite-splash $(DESTDIR)$(PREFIX)/bin/andesite-splash

test-splash: test-splash.c splash.c stb_image.h stb_truetype.h assets/background.jpg assets/logo.png assets/font.ttf
	$(CC) -std=gnu11 -Wall -Wextra -DASSETS='"assets"' $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ test-splash.c -lm

check: test-splash
	./test-splash
	python3 -B test-protocol.py

clean:
	rm -f andesite-splash test-splash

.PHONY: install check clean
