name=zlib
version=1.4
release=1
summary="Compression library implementing the deflate algorithm"
url="https://zlib.net/"
license="Zlib"
sources=("zlib-$version.tar.gz::https://github.com/madler/zlib/archive/refs/tags/v$version.tar.gz")
sha256=("4331355048e286908260fdbeaa0b8cf75ceaf2907c75855a093a6487c7032aaa")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib
	make
}
check() { make test; }
package() { make DESTDIR="$PKG" install; }
