name=elfutils
version=0.197
release=4
summary="Libraries to read ELF and DWARF: libelf and libdw"
url="https://sourceware.org/elfutils/"
# Utilities, dual-licensed libraries, and manuals, respectively.
license="GPL-3.0-or-later AND (GPL-2.0-or-later OR LGPL-3.0-or-later) AND GFDL-1.3-no-invariants-or-later"
sources=("https://sourceware.org/elfutils/ftp/$version/elfutils-$version.tar.bz2")
sha256=("1fdf525f22dcf796d99a99ba3ea00a1f7b1ae5421bc62e8443a708920b99b904")
depends=(musl gcc-libs musl-fts musl-obstack zlib bzip2 xz zstd bash coreutils findutils)
makedepends=(argp-standalone m4 pkgconf bsd-compat-headers)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib \
		--program-prefix=eu- --disable-debuginfod --disable-libdebuginfod --disable-nls --disable-werror
	make
}

package() {
	make DESTDIR="$PKG" install
	rm -f "${PKG:?}"/usr/lib/lib{asm,dw,elf}.a
	install -Dm 644 -t "$PKG/usr/share/licenses/elfutils" \
		COPYING COPYING-GPLV2 COPYING-LGPLV3 doc/COPYING-GFDL
}
