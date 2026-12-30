name=dotconf
version=1.4.1
release=1
summary="Reads configuration files"
url="https://github.com/williamh/dotconf"
license="LGPL-2.1-only"
sources=("dotconf-$version.tar.gz::https://github.com/williamh/dotconf/archive/refs/tags/v$version.tar.gz")
sha256=("5922c46cacf99b2ecc4853d28a2bda4a489292e73276e604bd9cba29dfca892d")
depends=(musl)
makedepends=(autoconf automake libtool)

build() {
	autoreconf -fi
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make
}

package() { make DESTDIR="$PKG" install; }
