name=htop
version=3.5.3
release=1
summary="Interactive process viewer"
url="https://htop.dev/"
license="GPL-2.0-or-later"
sources=("htop-$version.tar.gz::https://github.com/htop-dev/htop/archive/refs/tags/$version.tar.gz")
sha256=("edf25ee020a5263ffbef9eef5a8c14392bf74e78b3d5c8bc64d9343dd9a82605")
depends=(musl ncurses)
makedepends=(autoconf automake pkgconf)

build() {
	autoreconf -fi
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --enable-unicode --disable-sensors
	make
}
package() { make DESTDIR="$PKG" install; }
