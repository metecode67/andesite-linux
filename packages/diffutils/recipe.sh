name=diffutils
version=3.12
release=2
summary="Compares files"
url="https://www.gnu.org/software/diffutils/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/diffutils/diffutils-$version.tar.xz")
sha256=("7c8b7f9fc8609141fdea9cece85249d308624391ff61dedaf528fcb337727dfd")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-nls
	make
}
check() {
	make check
	sh "$RECIPE/test-sdiff-output.sh" "$PWD/src"
}
package() { make DESTDIR="$PKG" install; }
