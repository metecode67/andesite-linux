name=mandoc
version=1.14.6
release=4
summary="Manual page tools: man, apropos, mandoc"
url="https://mandoc.bsd.lv/"
license="ISC"
sources=(
	"https://mandoc.bsd.lv/snapshots/mandoc-$version.tar.gz"
	"man.conf"
)
sha256=("8bf0d570f01e70a6e124884088870cbed7537f36328d512909eb10cd53179d9c")
# post_remove runs rm under /bin/sh.
depends=(musl zlib less bash coreutils)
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
check() {
	make regress
	check_manual_index
}

check_manual_index() (
	PKG=$(mktemp -d)
	trap 'rm -rf -- "$PKG"' EXIT
	package
	local trigger="$PKG/usr/lib/quarry/triggers/man-database"
	grep -Fxq 'path = usr/share/man/' "$trigger"
	grep -Fxq 'run = /usr/bin/makewhatis -Q -T utf8 /usr/share/man' "$trigger"

	# Run the actual packaged indexer against only the staged manual tree.
	local page="$PKG/usr/share/man/man1/andesite-index-test.1.gz"
	local db="$PKG/usr/share/man"
	local bin="$PKG/usr/bin"
	"$bin/makewhatis" -Q -T utf8 "$db"
	printf '.TH ANDESITE-INDEX-TEST 1\n.SH NAME\nandesite-index-test \\- andesiteindextesttoken\n' | gzip > "$page"
	"$bin/makewhatis" -Q -T utf8 "$db"
	"$bin/apropos" -M "$db" andesiteindextesttoken | grep -Fq 'andesite-index-test(1)'
	rm "$page"
	"$bin/makewhatis" -Q -T utf8 "$db"
	local status=0
	"$bin/apropos" -M "$db" andesiteindextesttoken || status=$?
	test "$status" -eq 5
)
package() {
	make DESTDIR="$PKG" install
	install -Dm644 ../man.conf "$PKG/etc/man.conf"
	install -Dm644 "$RECIPE/man-database.trigger" "$PKG/usr/lib/quarry/triggers/man-database"
	# soelim would clash with groff
	mv "$PKG/usr/bin/soelim" "$PKG/usr/bin/msoelim"
	mv "$PKG/usr/share/man/man1/soelim.1" "$PKG/usr/share/man/man1/msoelim.1"
}
