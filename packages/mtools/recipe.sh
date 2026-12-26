name=mtools
version=4.0.50
release=1
summary="Work with FAT images without mounting them"
url="https://www.gnu.org/software/mtools/"
license="GPL-3.0-or-later"
sources=("https://ftp.gnu.org/gnu/mtools/mtools-$version.tar.gz")
sha256=("7f078accae7551c6b3a316ccd8296357329f7bbbc09583dcd1a2bbaeb081a7a4")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --infodir=/usr/share/info --without-x --disable-floppyd
	make
}

package() { make DESTDIR="$PKG" install; }
