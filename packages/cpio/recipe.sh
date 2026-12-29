name=cpio
version=2.15
release=1
summary="Archiver for cpio files, the format of initramfs images"
url="https://www.gnu.org/software/cpio/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/cpio/cpio-$version.tar.bz2")
sha256=("937610b97c329a1ec9268553fb780037bcfff0dcffe9725ebc4fd9c1aa9075db")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-nls CFLAGS="$CFLAGS -std=gnu17"
	make
}
check() { make check; }
package() {
	make DESTDIR="$PKG" install
	rm -r "$PKG/usr/libexec" "$PKG/usr/share/man/man8" # rmt, which tar has too
}
