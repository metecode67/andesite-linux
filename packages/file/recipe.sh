name=file
version=5.48
release=1
summary="Identifies file types"
url="https://www.darwinsys.com/file/"
license="BSD-2-Clause-Darwin"
sources=("https://astron.com/pub/file/file-$version.tar.gz")
sha256=("ed14656883b23a364b4057c05595d93252da9bc473d30106519519d0da141283")
depends=(musl zlib bzip2 xz zstd)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-static --enable-fsect-man5 --disable-libseccomp
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
