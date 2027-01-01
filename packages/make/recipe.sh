name=make
version=4.4.1
release=2
summary="Builds programs from their sources"
url="https://www.gnu.org/software/make/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/make/make-$version.tar.gz")
sha256=("dd16fb1d67bfab79a72f5e8390735c49e3e8e70b4945a15ab1f81ddb78658fb3")
depends=(musl bash)

build() {
	# written before C23, the default of GCC 16
	CFLAGS+=" -std=gnu17"
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-nls --without-guile
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
