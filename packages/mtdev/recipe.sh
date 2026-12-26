name=mtdev
version=1.1.7
release=1
summary="Multitouch protocol translation library"
url="https://bitmath.org/code/mtdev/"
license="MIT"
sources=("https://bitmath.org/code/mtdev/mtdev-$version.tar.bz2")
sha256=("a107adad2101fecac54ac7f9f0e0a0dd155d954193da55c2340c97f2ff1d814e")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
