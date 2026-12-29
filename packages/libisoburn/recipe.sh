name=libisoburn
version=1.5.8.pl02
release=1
summary="Create and burn ISO 9660 images with xorriso"
url="https://www.gnu.org/software/xorriso/"
license="GPL-3.0-or-later"
sources=("https://ftp.gnu.org/gnu/xorriso/xorriso-$version.tar.gz")
sha256=("b1455ecafbf0692ddafe1d71002a96f2ce2d77f4deae602678261ce033f97bc8")
depends=(musl zlib)
provides=(xorriso)

build() {
	./configure --prefix=/usr --disable-libreadline --disable-libbz2 --disable-libcdio
	make
}

package() { make DESTDIR="$PKG" install; rm -f "${PKG:?}/usr/bin/xorriso-tcltk"; }
