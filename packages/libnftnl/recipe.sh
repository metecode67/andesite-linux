name=libnftnl
version=1.3.2
release=1
summary="Library for the netlink interface of nf_tables"
url="https://netfilter.org/projects/libnftnl/"
license="GPL-2.0-or-later"
sources=("https://netfilter.org/pub/libnftnl/libnftnl-$version.tar.xz")
sha256=("c97abc3409f8fa396b4462b2bb7f147a3a47a4ddc97cfa0b2f18890c9cfde8b0")
depends=(musl libmnl)
makedepends=(pkgconf linux-headers)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make
}
package() { make DESTDIR="$PKG" install; }
