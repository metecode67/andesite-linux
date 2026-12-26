name=libffi
version=3.8.3
release=1
summary="Foreign function interface library"
url="https://sourceware.org/libffi/"
license="MIT"
sources=("https://github.com/libffi/libffi/releases/download/v$version/libffi-$version.tar.gz")
sha256=("ec4eced49619165c5a18a66b00a0a501250e74eb1b0e7b6547c8beabf95a98e2")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-exec-static-tramp --disable-multi-os-directory
	make
}
package() { make DESTDIR="$PKG" install; }
