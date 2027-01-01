name=grep
version=3.12
release=2
summary="Searches text for patterns"
url="https://www.gnu.org/software/grep/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/grep/grep-$version.tar.xz")
sha256=("2649b27c0e90e632eadcd757be06c6e9a4f48d941de51e7c0f83ff76408a07b9")
depends=(musl pcre2 bash)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-nls --enable-perl-regexp
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
