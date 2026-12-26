name=nghttp2
version=1.72.0
release=1
summary="HTTP/2 library"
url="https://nghttp2.org/"
license="MIT"
sources=("https://github.com/nghttp2/nghttp2/releases/download/v$version/nghttp2-$version.tar.xz")
sha256=("19c0d906518f5bdd83d15a682380c5feada51af719ba80060d0d8b770ee7ef6e")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --enable-lib-only --disable-static
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
