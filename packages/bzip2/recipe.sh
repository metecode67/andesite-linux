name=bzip2
version=1.0.8
release=5
summary="Block-sorting file compressor"
url="https://sourceware.org/bzip2/"
license="bzip2-1.0.6"
sources=("https://sourceware.org/pub/bzip2/bzip2-$version.tar.gz")
sha256=("ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269")
depends=(musl bash coreutils diffutils grep sed less)

prepare() {
	sed -i 's/^CFLAGS=.*/CFLAGS+= -D_FILE_OFFSET_BITS=64/' Makefile
	sed -i 's/^CFLAGS=.*/CFLAGS+= -fPIC -D_FILE_OFFSET_BITS=64/; s/\$(CC) -shared/$(CC) $(LDFLAGS) -shared/' Makefile-libbz2_so
}
build() {
	make -f Makefile-libbz2_so
	make clean # leaves the shared library
	make bzip2 bzip2recover libbz2.a
}
check() {
	make test
	sh "$RECIPE/test-bzdiff-status.sh"
	sh "$RECIPE/test-bzmore-pager.sh"
}
package() {
	make PREFIX="$PKG/usr" install
	rm -rf "$PKG/usr/man" "$PKG"/usr/bin/bz{cmp,egrep,fgrep,less}
	local man="$PKG/usr/share/man/man1" alias
	install -Dm644 -t "$man" bzip2.1 bzdiff.1 bzgrep.1 bzmore.1
	# Keep the alias pages dropped with upstream's /usr/man. mkpkg also
	# compresses the relative symlink targets when it compresses the pages.
	for alias in bunzip2 bzcat bzip2recover; do
		ln -s bzip2.1 "$man/$alias.1"
	done
	for alias in bzegrep bzfgrep; do
		ln -s bzgrep.1 "$man/$alias.1"
	done
	ln -s bzdiff.1 "$man/bzcmp.1"
	ln -s bzmore.1 "$man/bzless.1"
	install -m755 "libbz2.so.$version" "$PKG/usr/lib/"
	ln -s "libbz2.so.$version" "$PKG/usr/lib/libbz2.so.1.0"
	ln -s "libbz2.so.$version" "$PKG/usr/lib/libbz2.so.1"
	ln -s "libbz2.so.$version" "$PKG/usr/lib/libbz2.so"
	ln -sf bzip2 "$PKG/usr/bin/bunzip2"
	ln -sf bzip2 "$PKG/usr/bin/bzcat"
	ln -s bzdiff "$PKG/usr/bin/bzcmp"
	ln -s bzgrep "$PKG/usr/bin/bzegrep"
	ln -s bzgrep "$PKG/usr/bin/bzfgrep"
	ln -s bzmore "$PKG/usr/bin/bzless"
	mkdir -p "$PKG/usr/lib/pkgconfig"
	cat >"$PKG/usr/lib/pkgconfig/bzip2.pc" <<-EOF
	prefix=/usr
	libdir=\${prefix}/lib
	includedir=\${prefix}/include

	Name: bzip2
	Description: Block-sorting file compressor
	Version: $version
	Libs: -L\${libdir} -lbz2
	Cflags: -I\${includedir}
	EOF
}
