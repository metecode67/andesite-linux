name=argp-standalone
version=1.5.0
release=1
summary="argp argument parser for musl"
url="https://github.com/argp-standalone/argp-standalone"
license="LGPL-2.0-or-later"
sources=("argp-standalone-$version.tar.gz::https://github.com/argp-standalone/argp-standalone/archive/refs/tags/$version.tar.gz")
sha256=("c29eae929dfebd575c38174f2c8c315766092cec99a8f987569d0cad3c6d64f6")
depends=(musl)
makedepends=(autoconf automake libtool)

build() {
	autoreconf -vif
	./configure --prefix=/usr --libdir=/usr/lib CFLAGS="$CFLAGS -fPIC -std=gnu17"
	make
}
package() {
	install -Dm644 libargp.a "$PKG/usr/lib/libargp.a"
	install -Dm644 argp.h "$PKG/usr/include/argp.h"
}
