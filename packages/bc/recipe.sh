name=bc
version=1.08.2
release=1
summary="Arbitrary precision calculator, with dc"
url="https://www.gnu.org/software/bc/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/bc/bc-$version.tar.gz")
sha256=("ae470fec429775653e042015edc928d07c8c3b2fc59765172a330d3d87785f86")
depends=(musl readline)
makedepends=(flex bison)

build() {
	# written before C23, the default of GCC 16
	CFLAGS+=" -std=gnu17"
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --with-readline
	make MAKEINFO=true
}
check() { make check; }
package() { make MAKEINFO=true DESTDIR="$PKG" install; }
