name=gdb
version=18.1
release=2
summary="GNU debugger"
url="https://www.gnu.org/software/gdb/"
license="GPL-3.0-or-later"
sources=("https://ftp.gnu.org/gnu/gdb/gdb-$version.tar.xz")
sha256=("cd9fc3fe2b47743840e42c1592d3d87f8302eb18639c0b8b4ba0898002e2348f")
depends=(musl gcc-libs ncurses readline expat gmp mpfr xz zlib zstd python binutils gawk)
makedepends=(linux-headers bison flex pkgconf)

build() {
	mkdir build && cd build
	../configure --prefix=/usr --sysconfdir=/etc --libdir=/usr/lib --disable-nls \
		--with-system-readline --with-system-zlib --with-expat --with-lzma --with-python=/usr/bin/python3 \
		--with-system-gdbinit=/etc/gdb/gdbinit --enable-tui --disable-source-highlight \
		--disable-binutils --disable-ld --disable-gas --disable-gold --disable-gprof --disable-gprofng --disable-sim
	make MAKEINFO=true
}
package() {
	cd build
	make MAKEINFO=true DESTDIR="$PKG" install-gdb install-gdbserver
}
