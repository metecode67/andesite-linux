name=mtools
version=4.0.51
release=4
summary="Work with FAT images without mounting them"
url="https://www.gnu.org/software/mtools/"
license="GPL-3.0-or-later"
sources=("https://ftp.gnu.org/gnu/mtools/mtools-$version.tar.gz")
sha256=("368d0b601724513f14feed232c4deba0cf24167fdab58dd5eb3f5938e42fb817")
depends=(musl coreutils diffutils tar gzip bash)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --infodir=/usr/share/info --without-x --disable-floppyd
	make
}

check() { sh "$RECIPE/test-tgz.sh" "$PWD/scripts/tgz"; }

package() { make DESTDIR="$PKG" install; }
