name=sonic
version=0.2.0
release=1
summary="Speeds up speech without raising its pitch"
url="https://github.com/waywardgeek/sonic"
license="Apache-2.0"
sources=("sonic-$version.tar.gz::https://github.com/waywardgeek/sonic/archive/refs/tags/release-$version.tar.gz")
sha256=("c7827ce576838467590ffa1f935fbe1049e896dfed6c515cf569ad3779c24085")
depends=(musl)

build() {
	# The Makefile also builds a program that draws, for which it wants FFTW.
	gcc $CFLAGS -fPIC -shared -Wl,-soname,libsonic.so.0 $LDFLAGS -o "libsonic.so.$version" sonic.c -lm
}

package() {
	install -Dm 755 "libsonic.so.$version" "$PKG/usr/lib/libsonic.so.$version"
	ln -s "libsonic.so.$version" "$PKG/usr/lib/libsonic.so.0"
	ln -s libsonic.so.0 "$PKG/usr/lib/libsonic.so"
	install -Dm 644 sonic.h "$PKG/usr/include/sonic.h"
}
