name=libmnl
version=1.0.5
release=1
summary="Minimal library for Netlink developers"
url="https://netfilter.org/projects/libmnl/"
license="LGPL-2.1-or-later"
sources=("https://netfilter.org/pub/libmnl/libmnl-$version.tar.bz2")
sha256=("274b9b919ef3152bfb3da3a13c950dd60d6e2bcd54230ffeca298d03b40d0525")
depends=(musl)
makedepends=(linux-headers)

build() {
	./configure --prefix=/usr --libdir=/usr/lib
	make
}
package() { make DESTDIR="$PKG" install; }
