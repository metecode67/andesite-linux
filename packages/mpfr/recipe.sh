name=mpfr
version=4.2.2
release=1
summary="Multiple precision floating point arithmetic"
url="https://www.mpfr.org/"
license="LGPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/mpfr/mpfr-$version.tar.xz")
sha256=("b67ba0383ef7e8a8563734e2e889ef5ec3c3b898a01d00fa0a6869ad81c6ce01")
depends=(musl gmp)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-static
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
