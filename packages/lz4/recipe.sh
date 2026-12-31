name=lz4
version=1.12.0
release=2
summary="Extremely fast compression algorithm"
url="https://lz4.org/"
license="BSD-2-Clause AND GPL-2.0-or-later"
sources=("lz4-$version.tar.gz::https://github.com/lz4/lz4/archive/refs/tags/v$version.tar.gz")
sha256=("90da509d3f0e5d4c6457ab1046a32c986a8e0785ab899086df1cffbcc2220954")
depends=(musl)

build() { make PREFIX=/usr; }
check() { make -C tests test-lz4 test-lz4c; }
package() { make PREFIX=/usr DESTDIR="$PKG" install; }
