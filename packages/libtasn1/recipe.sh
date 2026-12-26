name=libtasn1
version=4.21.0
release=1
summary="ASN.1 library"
url="https://www.gnu.org/software/libtasn1/"
license="LGPL-2.1-or-later"
sources=("https://ftp.gnu.org/gnu/libtasn1/libtasn1-$version.tar.gz")
sha256=("1d8a444a223cc5464240777346e125de51d8e6abf0b8bac742ac84609167dc87")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-doc
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
