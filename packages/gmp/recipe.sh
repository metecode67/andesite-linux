name=gmp
version=6.3.0
release=1
summary="Arbitrary precision arithmetic"
url="https://gmplib.org/"
license="LGPL-3.0-or-later OR GPL-2.0-or-later"
sources=("https://mirrors.kernel.org/gnu/gmp/gmp-$version.tar.xz")
sha256=("a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898")
depends=(musl gcc-libs)

prepare() {
	# the "long long" probe is not valid C23, GCC's default
	sed -i '/long long t1;/,+1s/()/(...)/' configure
}
build() {
	./configure --prefix=/usr --libdir=/usr/lib --build="$TARGET" --enable-cxx --enable-fat --disable-static
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
