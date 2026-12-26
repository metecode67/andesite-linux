name=libnl
version=3.12.0
release=1
summary="Netlink protocol libraries"
url="https://github.com/thom311/libnl"
license="LGPL-2.1-only"
sources=("https://github.com/thom311/libnl/releases/download/libnl${version//./_}/libnl-$version.tar.gz")
sha256=("fc51ca7196f1a3f5fdf6ffd3864b50f4f9c02333be28be4eeca057e103c0dd18")
depends=(musl)
makedepends=(flex bison pkgconf linux-headers)
conffiles=(/etc/libnl/classid /etc/libnl/pktloc)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --libdir=/usr/lib --sbindir=/usr/bin --disable-static
	make
}
package() { make DESTDIR="$PKG" install; }
