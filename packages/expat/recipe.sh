name=expat
version=2.11.0
release=1
summary="Stream oriented XML parser"
url="https://libexpat.github.io/"
license="MIT"
sources=("https://github.com/libexpat/libexpat/releases/download/R_${version//./_}/expat-$version.tar.xz")
sha256=("61e7614b602201c28a189dafee78f5bceaee192bbde46a930752ff09cf5542fa")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --without-docbook --disable-static
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
