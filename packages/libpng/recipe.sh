name=libpng
version=1.6.59
release=2
summary="PNG reference library"
url="http://www.libpng.org/"
license="libpng-2.0"
sources=("https://downloads.sourceforge.net/libpng/libpng-$version.tar.xz")
sha256=("d80dd2a38a37f803cb9b6ac7b14bd6e74ddc3b654780a8380bdf93523fdb4389")
depends=(zlib bash coreutils)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make -j"$JOBS"
}

check() { make check; }

package() { make DESTDIR="$PKG" install; }
