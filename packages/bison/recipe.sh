name=bison
version=3.8.2
release=3
summary="Parser generator"
url="https://www.gnu.org/software/bison/"
license="GPL-3.0-or-later WITH Bison-exception-2.2"
sources=("https://mirrors.kernel.org/gnu/bison/bison-$version.tar.xz")
sha256=("9bba0214ccf7f1079c5d59210045227bcf619519840ebfa80cd3849cff5a5bf2")
depends=(musl m4 gettext bash coreutils sed)

build() {
	./configure --prefix=/usr --disable-nls
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
