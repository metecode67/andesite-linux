name=dosfstools
version=4.2
release=1
summary="Make and check FAT file systems"
url="https://github.com/dosfstools/dosfstools"
license="GPL-3.0-or-later"
sources=("https://github.com/dosfstools/dosfstools/releases/download/v$version/dosfstools-$version.tar.gz")
sha256=("64926eebf90092dca21b14259a5301b7b98e7b1943e8a201c7d726084809b527")
depends=(musl)

build() {
	./configure --prefix=/usr --sbindir=/usr/bin --enable-compat-symlinks --without-iconv
	make
}

package() { make DESTDIR="$PKG" install; }
