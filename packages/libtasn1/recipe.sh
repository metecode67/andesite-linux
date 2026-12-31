name=libtasn1
version=4.21.0
release=2
summary="ASN.1 library"
url="https://www.gnu.org/software/libtasn1/"
license="LGPL-2.1-or-later"
sources=("https://ftp.gnu.org/gnu/libtasn1/libtasn1-$version.tar.gz")
sha256=("1d8a444a223cc5464240777346e125de51d8e6abf0b8bac742ac84609167dc87")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-doc
	# The src directory holds only GPL-3.0-or-later command line tools, which
	# nothing in the image needs; the library is installed from lib/.
	make -C lib -j"$JOBS"
}

package() { make -C lib DESTDIR="$PKG" install; }
