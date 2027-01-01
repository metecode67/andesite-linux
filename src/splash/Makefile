# Static, because it runs in the initramfs.
CFLAGS ?= -O2 -g
PREFIX ?= /usr

andesite-splash: splash.c stb_image.h stb_truetype.h assets/background.jpg assets/logo.png assets/font.ttf
	$(CC) -std=gnu11 -Wall -Wextra -DASSETS='"assets"' $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -static -o $@ splash.c -lm

install: andesite-splash
	install -Dm 755 andesite-splash $(DESTDIR)$(PREFIX)/bin/andesite-splash

test-splash: test-splash.c splash.c stb_image.h stb_truetype.h assets/background.jpg assets/logo.png assets/font.ttf
	$(CC) -std=gnu11 -Wall -Wextra -DASSETS='"assets"' $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ test-splash.c -lm

check: andesite-splash test-splash
	@if command -v file >/dev/null 2>&1; then \
		file andesite-splash | grep -Eq 'statically linked|static-pie linked' || \
			{ echo "andesite-splash is not statically linked" >&2; exit 1; }; \
	elif command -v readelf >/dev/null 2>&1; then \
		! readelf -l andesite-splash | grep -q 'INTERP' || \
			{ echo "andesite-splash has a PT_INTERP" >&2; exit 1; }; \
	else \
		echo "cannot verify andesite-splash is static: need file or readelf" >&2; \
		exit 1; \
	fi
	./test-splash
	python3 -B test-protocol.py

clean:
	rm -f andesite-splash test-splash

.PHONY: install check clean
