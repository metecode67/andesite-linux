name=gzip
version=1.15
release=4
summary="File compressor"
url="https://www.gnu.org/software/gzip/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/gzip/gzip-$version.tar.xz")
sha256=("9aa0cc780dec156b8282844833b342ab7cb08c25d2cd9a1869cdd0df31deff48")
depends=(musl bash coreutils diffutils grep sed less)

build() {
	# written before C23, the default of GCC 16
	CFLAGS+=" -std=gnu17"
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
check() {
	make check
	sh "$RECIPE/test-zforce.sh"
	sh "$RECIPE/test-zmore.sh"
}
package() { make DESTDIR="$PKG" install; }
