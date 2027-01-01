name=automake
version=1.20
release=3
summary="Generates Makefile.in files"
url="https://www.gnu.org/software/automake/"
license="GPL-2.0-or-later"
sources=("https://mirrors.kernel.org/gnu/automake/automake-$version.tar.xz")
sha256=("f6f34dad4cbe395715762b0710f7c511e39bd5cf777e6b95818ccbecf7714248")
depends=(bash perl autoconf gawk coreutils grep sed)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
