name=libtool
version=2.6.2
release=3
summary="Generic library support script"
url="https://www.gnu.org/software/libtool/"
license="GPL-2.0-or-later AND LGPL-2.0-or-later"
sources=("https://mirrors.kernel.org/gnu/libtool/libtool-$version.tar.xz")
sha256=("2ef1067c16c97db930fd740cc9bc3d3ba9a583804ae5ac42cc3e8719e49e191e")
depends=(musl bash autoconf automake coreutils grep sed diffutils findutils binutils)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
