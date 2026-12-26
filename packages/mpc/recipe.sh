name=mpc
version=1.4.1
release=1
summary="Complex arithmetic with arbitrary precision"
url="https://www.multiprecision.org/mpc/"
license="LGPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/mpc/mpc-$version.tar.xz")
sha256=("91204cd32f164bd3b7c992d4a6a8ce6519511aadab30f78b6982d0bf8d73e931")
depends=(musl gmp mpfr)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-static
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
