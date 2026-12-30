name=jq
version=1.8.2
release=1
summary="Command line JSON processor"
url="https://jqlang.org/"
license="MIT"
sources=("https://github.com/jqlang/jq/releases/download/jq-$version/jq-$version.tar.gz")
sha256=("71b8d6e8f5fe81f6c6d0d110e3892251f6ce76ed095abd315e26e6e1193af3af")
depends=(musl oniguruma)
makedepends=(tzdata) # for its tests

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --with-oniguruma=/usr --disable-docs
	make
}
check() { make check; }
package() {
	make DESTDIR="$PKG" install
	[ -f "$PKG/usr/share/man/man1/jq.1" ] || install -Dm 644 jq.1.prebuilt "$PKG/usr/share/man/man1/jq.1"
}
