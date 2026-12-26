name=patch
version=2.8.1
release=1
summary="Applies diffs"
url="https://savannah.gnu.org/projects/patch/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/patch/patch-$version.tar.xz")
sha256=("3240c7959c5347c8ed347e3c4201c0337bf4240d5cf09d68889e58eeaba30e17")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
