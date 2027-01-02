name=ncurses
version=6.6
release=3
summary="Terminal handling library with wide character support, and terminfo"
url="https://invisible-island.net/ncurses/"
license="MIT"
sources=("https://mirrors.kernel.org/gnu/ncurses/ncurses-$version.tar.gz")
sha256=("355b4cbbed880b0381a04c46617b7656e362585d52e9cf84a67e2009b749ff11")
depends=(musl gcc-libs bash coreutils sed)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --mandir=/usr/share/man \
		--with-shared --with-cxx-shared --without-debug --without-ada \
		--without-tests --enable-widec --enable-overwrite --enable-pc-files \
		--with-pkg-config-libdir=/usr/lib/pkgconfig --disable-stripping \
		--with-default-terminfo-dir=/usr/share/terminfo \
		--with-terminfo-dirs=/etc/terminfo:/usr/share/terminfo:/usr/lib/terminfo \
		--with-manpage-format=normal --enable-sp-funcs --enable-symlinks
	make
}
check() (
	PKG=$(mktemp -d)
	trap 'rm -rf -- "$PKG"' EXIT
	package
	local lib
	for lib in ncurses ncurses++ form panel menu; do
		test "$(readlink "$PKG/usr/lib/lib$lib.a")" = "lib${lib}w.a"
	done
	for lib in curses tinfo; do
		test "$(readlink "$PKG/usr/lib/lib$lib.a")" = libncursesw.a
	done
	export TERMINFO="$PKG/usr/share/terminfo"
	for lib in ncurses curses tinfo; do
		"${CC:-cc}" $CFLAGS -static -I"$PKG/usr/include" -L"$PKG/usr/lib" \
			"$RECIPE/test-static.c" -lform -lmenu -lpanel "-l$lib" $LDFLAGS -o "$PKG/test-static"
		"$PKG/test-static"
	done
	"${CXX:-c++}" $CXXFLAGS -static -I"$PKG/usr/include" -L"$PKG/usr/lib" \
		"$RECIPE/test-static.cc" -lncurses++ -lform -lmenu -lpanel -lncurses $LDFLAGS -o "$PKG/test-static-cxx"
	"$PKG/test-static-cxx"
)

package() {
	local lib
	make DESTDIR="$PKG" install
	# The wide library serves everybody; programs asking for the old names get it.
	for lib in ncurses ncurses++ form panel menu; do
		echo "INPUT(-l${lib}w)" >"$PKG/usr/lib/lib$lib.so"
		ln -sf "lib${lib}w.a" "$PKG/usr/lib/lib$lib.a"
		ln -sf "${lib}w.pc" "$PKG/usr/lib/pkgconfig/$lib.pc"
	done
	for lib in curses tinfo; do
		echo "INPUT(-lncursesw)" >"$PKG/usr/lib/lib$lib.so"
		ln -sf libncursesw.a "$PKG/usr/lib/lib$lib.a"
	done
	ln -s ncursesw.pc "$PKG/usr/lib/pkgconfig/tinfo.pc"
	# Everything a rescue shell needs also works with /usr/share missing.
	rm -f "$PKG/usr/lib/terminfo"
}
