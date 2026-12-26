name=musl-fts
version=1.2.7
release=1
summary="fts(3) file hierarchy functions for musl"
url="https://github.com/void-linux/musl-fts"
license="BSD-3-Clause"
sources=("musl-fts-$version.tar.gz::https://github.com/void-linux/musl-fts/archive/refs/tags/v$version.tar.gz")
sha256=("49ae567a96dbab22823d045ffebe0d6b14b9b799925e9ca9274d47d26ff482a6")
depends=(musl)
makedepends=(autoconf automake libtool pkgconf)

build() {
	./bootstrap.sh
	./configure --prefix=/usr --libdir=/usr/lib --enable-static
	make
}
package() { make DESTDIR="$PKG" install; }
