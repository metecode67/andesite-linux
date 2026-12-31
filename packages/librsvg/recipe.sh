# A small GdkPixbuf module built with the embedded nanosvg headers (pinned
# from memononen/nanosvg commit 239e102ec2c691f2902e20ace2ed36ee4a35cfe6);
# see nanosvg-LICENSE.txt. The distribution does not carry a Rust toolchain,
# so this standalone loader replaces the GNOME librsvg package.
name=librsvg
version=1.0.0
release=1
summary="SVG image loader for GdkPixbuf"
url="https://github.com/metecode67/andesite-linux"
license="Zlib AND MIT"
depends=(glib gdk-pixbuf)
makedepends=(pkgconf)

build() {
	local flags="$(pkg-config --cflags --libs gdk-pixbuf-2.0) -lm"
	gcc $CFLAGS -std=gnu11 -Wall -Wextra -fPIC -shared -Wl,-soname,libpixbufloader-svg.so \
		-I"$RECIPE" $LDFLAGS -o "$SRC/libpixbufloader-svg.so" "$RECIPE/loader.c" $flags
}

check() {
	gdk-pixbuf-query-loaders ./libpixbufloader-svg.so > loaders.cache
	grep -q '^"image/svg+xml" ' loaders.cache
}

package() {
	install -Dm755 "$SRC/libpixbufloader-svg.so" \
		"$PKG/usr/lib/gdk-pixbuf-2.0/2.10.0/loaders/libpixbufloader-svg.so"
}
