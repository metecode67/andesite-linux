name=tar
version=1.35
release=2
summary="Archiver"
url="https://www.gnu.org/software/tar/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/tar/tar-$version.tar.xz")
sha256=("4d62ff37342ec7aed748535323930c7cf94acf71c3591882b26a7ea50f3edc16")
depends=(musl gzip bzip2 xz zstd)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-nls --without-selinux
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
