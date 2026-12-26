name=musl-obstack
version=1.2.3
release=1
summary="obstack functions for musl"
url="https://github.com/void-linux/musl-obstack"
license="LGPL-2.1-or-later"
sources=("musl-obstack-$version.tar.gz::https://github.com/void-linux/musl-obstack/archive/refs/tags/v$version.tar.gz")
sha256=("9ffb3479b15df0170eba4480e51723c3961dbe0b461ec289744622db03a69395")
depends=(musl)
makedepends=(autoconf automake libtool pkgconf)

build() {
	./bootstrap.sh
	./configure --prefix=/usr --libdir=/usr/lib --enable-static
	make
}
package() { make DESTDIR="$PKG" install; }
