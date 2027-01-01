name=npth
version=1.8
release=1
summary="Portable threads library of GnuPG"
url="https://gnupg.org/"
license="LGPL-2.1-or-later"
sources=("https://gnupg.org/ftp/gcrypt/npth/npth-$version.tar.bz2")
sha256=("8bd24b4f23a3065d6e5b26e98aba9ce783ea4fd781069c1b35d149694e90ca3e")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-tests
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
