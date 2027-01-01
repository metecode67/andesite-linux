name=gawk
version=5.4.2
release=2
summary="GNU awk; also awk"
url="https://www.gnu.org/software/gawk/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/gawk/gawk-$version.tar.xz")
sha256=("b95e4909533b5f988c6b5e5539b3b3ddf76e7d7df02ca2e5b5b7d6f62db78e6a")
depends=(musl readline mpfr gmp bash coreutils diffutils grep sed)
provides=(awk)
conffiles=(/etc/profile.d/gawk.sh)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --libexecdir=/usr/lib --sysconfdir=/etc --disable-nls
	make
}
# Four of the tests cannot pass here: testext (musl words an error message differently), case-check (musl's
# case table has no pair for U+1E9E), clos1way6 (order of two lines) and pma (refuses to run as root).
check() {
	make check && return
	(cd test && echo _*) | tr ' ' '\n' | grep -vxE '_(testext|case-check|clos1way6|pma)' || return 0
	PAGER=cat make -C test diffout
	return 1
}
package() {
	make DESTDIR="$PKG" install
	rm "$PKG/etc/profile.d/gawk.csh"
	ln -sf gawk "$PKG/usr/bin/awk"
	ln -sf gawk.1 "$PKG/usr/share/man/man1/awk.1"
}
