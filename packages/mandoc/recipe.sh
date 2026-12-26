name=mandoc
version=1.14.6
release=1
summary="Manual page tools: man, apropos, mandoc"
url="https://mandoc.bsd.lv/"
license="ISC"
sources=(
	"https://mandoc.bsd.lv/snapshots/mandoc-$version.tar.gz"
	"man.conf"
)
sha256=("8bf0d570f01e70a6e124884088870cbed7537f36328d512909eb10cd53179d9c")
depends=(musl zlib less)
provides=(man)
conffiles=(/etc/man.conf)

build() {
	cat >configure.local <<-EOF
	PREFIX=/usr
	BINDIR=/usr/bin
	SBINDIR=/usr/bin
	LIBDIR=/usr/lib
	MANDIR=/usr/share/man
	INCLUDEDIR=/usr/include/mandoc
	MANPATH_DEFAULT="/usr/share/man:/usr/local/share/man"
	MANPATH_BASE="/usr/share/man"
	MANM_MANCONF=man.conf
	OSNAME="$DISTRO_NAME"
	UTF8_LOCALE=C.UTF-8
	CC=gcc
	CFLAGS="$CFLAGS -std=gnu17"
	LDFLAGS="$LDFLAGS"
	LN="ln -sf"
	EOF
	./configure
	make
}
check() { make regress; }
package() {
	make DESTDIR="$PKG" install
	install -Dm644 ../man.conf "$PKG/etc/man.conf"
	# soelim would clash with groff
	mv "$PKG/usr/bin/soelim" "$PKG/usr/bin/msoelim"
	mv "$PKG/usr/share/man/man1/soelim.1" "$PKG/usr/share/man/man1/msoelim.1"
}
