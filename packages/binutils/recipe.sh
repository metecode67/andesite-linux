name=binutils
version=2.47
release=2
summary="Assembler, linker and tools for object files"
url="https://www.gnu.org/software/binutils/"
license="GPL-3.0-or-later AND LGPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/binutils/binutils-$version.tar.xz")
sha256=("154ab23b60070e8f27013c22977f1129425d67d1e8acd6e13010e617811e4cff")
depends=(musl zlib zstd)
# --with-zstd requires libzstd.pc. The bootstrap seed only supplies the zstd command.
makedepends=(zstd)

build() {
	mkdir build && cd build
	../configure --prefix=/usr --libdir=/usr/lib --sbindir=/usr/bin --sysconfdir=/etc \
		--build="$TARGET" --host="$TARGET" --target="$TARGET" \
		--disable-multilib --disable-nls --disable-werror --disable-gprofng --disable-gdb \
		--enable-shared --enable-plugins --enable-ld=default --enable-relro \
		--enable-deterministic-archives --enable-new-dtags --enable-default-hash-style=gnu \
		--enable-targets=x86_64-pep --with-lib-path=/usr/lib:/usr/local/lib \
		--with-system-zlib --with-zstd
	make MAKEINFO=true
}
check() { make -C build MAKEINFO=true -k check-ld check-gas; }
package() {
	make -C build MAKEINFO=true DESTDIR="$PKG" tooldir=/usr install
}
