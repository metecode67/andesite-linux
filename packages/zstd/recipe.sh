name=zstd
version=1.6.0
release=3
summary="Zstandard fast compression algorithm, tools and library"
url="https://facebook.github.io/zstd/"
license="BSD-3-Clause OR GPL-2.0-only"
sources=("zstd-$version.tar.gz::https://github.com/facebook/zstd/archive/refs/tags/v$version.tar.gz")
sha256=("289bb207935e5b4f241239f9832e665fa6b9636c3f87f479e125371e13842b8e")
depends=(musl zlib xz lz4 bash grep less)

build() {
	make PREFIX=/usr LIBDIR=/usr/lib lib-mt
	make PREFIX=/usr LIBDIR=/usr/lib -C programs zstd
}
check() {
	make -C tests test-zstd
	sh "$RECIPE/test-zstdgrep-stdin.sh"
}
package() {
	make PREFIX=/usr LIBDIR=/usr/lib DESTDIR="$PKG" install
}
