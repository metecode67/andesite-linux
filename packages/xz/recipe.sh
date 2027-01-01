name=xz
version=5.8.5
release=2
summary="XZ and LZMA compression tools and library"
url="https://tukaani.org/xz/"
license="0BSD AND LGPL-2.1-or-later AND GPL-2.0-or-later"
sources=("https://github.com/tukaani-project/xz/releases/download/v$version/xz-$version.tar.gz")
sha256=("7393bd41ebac79c9817547f27b599a55db5574978f5902453f5a9e6665fec789")
depends=(musl bash coreutils diffutils grep sed)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-nls --disable-doc
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
