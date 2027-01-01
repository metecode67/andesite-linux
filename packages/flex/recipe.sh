name=flex
version=2.7.26
release=2
summary="Fast lexical analyser generator"
url="https://github.com/westes/flex"
license="BSD-3-Clause-flex"
sources=("https://github.com/westes/flex/releases/download/v$version/flex-$version.tar.gz")
sha256=("418b74589bac73cfedf49730422a8ec6bc20f68ff564e9e65aa9a8873f18f0bc")
depends=(musl m4)

build() {
	# written before C23, the default of GCC 16
	CFLAGS+=" -std=gnu17"
	./configure --prefix=/usr --disable-nls --disable-static
	make
}
check() { make check; }
package() {
	make DESTDIR="$PKG" install
	# Programs built with the lex alias also expect the -ll linker name.
	ln -s libfl.so "$PKG/usr/lib/libl.so"
	ln -s flex "$PKG/usr/bin/lex"
	ln -s flex.1 "$PKG/usr/share/man/man1/lex.1"
}
