name=gcc
version=16.2.0
release=2
summary="GNU compilers for C and C++"
url="https://gcc.gnu.org/"
license="GPL-3.0-or-later WITH GCC-exception-3.1"
sources=("https://mirrors.kernel.org/gnu/gcc/gcc-$version/gcc-$version.tar.xz")
sha256=("e6738e29597f733270731aa90600f37ffdc045079dfc27ec7e8192cc81085c3e")
depends=(musl linux-headers binutils gcc-libs gmp mpfr mpc zlib zstd bash)
subpackages=(gcc-libs)
summary_gcc_libs="Run-time libraries of GCC: libgcc_s, libstdc++, libatomic, libgomp"
depends_gcc_libs=(musl)

prepare() {
	# 64-bit libraries are in lib, there is no lib64
	sed -i '/m64=/s/lib64/lib/' gcc/config/i386/t-linux64
}
build() {
	mkdir build && cd build
	../configure --prefix=/usr --libdir=/usr/lib --libexecdir=/usr/lib \
		--build="$TARGET" --host="$TARGET" --target="$TARGET" \
		--with-pkgversion="$DISTRO_NAME" --enable-languages=c,c++,lto \
		--disable-multilib --disable-nls --disable-bootstrap --disable-werror \
		--disable-libsanitizer --disable-libssp --disable-libvtv --disable-libitm \
		--disable-libquadmath --disable-libstdcxx-pch --disable-symvers \
		--disable-fixincludes \
		--enable-default-pie --enable-default-ssp --enable-cet=auto \
		--enable-__cxa_atexit --enable-initfini-array --enable-threads=posix \
		--enable-shared --enable-tls --enable-lto --enable-plugin \
		--enable-linker-build-id --enable-checking=release \
		--with-linker-hash-style=gnu --with-arch=x86-64 --with-tune=generic \
		--with-system-zlib --with-zstd
	make MAKEINFO=true
}
package() {
	local dir
	make -C build MAKEINFO=true DESTDIR="$PKG" install
	ln -s gcc "$PKG/usr/bin/cc"
	ln -sf "$TARGET-gcc" "$PKG/usr/bin/$TARGET-cc"
	mkdir -p "$PKG/usr/lib/bfd-plugins"
	ln -s "../gcc/$TARGET/$version/liblto_plugin.so" "$PKG/usr/lib/bfd-plugins/"
	# gdb's pretty printers are not a library
	dir=$PKG/usr/share/gdb/auto-load/usr/lib
	mkdir -p "$dir"
	mv "$PKG"/usr/lib/*-gdb.py "$dir/"
	# c89 and c99 are what POSIX calls the compiler
	printf '#!/bin/sh\nexec gcc -std=c89 -pedantic "$@"\n' >"$PKG/usr/bin/c89"
	printf '#!/bin/sh\nexec gcc -std=c99 "$@"\n' >"$PKG/usr/bin/c99"
	chmod 755 "$PKG/usr/bin/c89" "$PKG/usr/bin/c99"
}
package_gcc_libs() {
	local lib
	mkdir -p "$SUBPKG/usr/lib"
	for lib in gcc_s stdc++ atomic gomp; do
		mv "$PKG/usr/lib/lib$lib.so".[0-9]* "$SUBPKG/usr/lib/"
	done
}
