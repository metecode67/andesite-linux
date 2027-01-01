name=strace
version=7.4
release=3
summary="Traces system calls"
url="https://strace.io/"
license="LGPL-2.1-or-later AND GPL-2.0-or-later"
sources=("https://github.com/strace/strace/releases/download/v$version/strace-$version.tar.xz")
sha256=("0f25f761009ddf1da342570ee30ebcda48306a30a88c3689aa99f7ee8f4ec2b4")
depends=(musl ncurses bash grep)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --enable-mpers=no
	make
}
check() (
	local PKG
	PKG=$(mktemp -d)
	trap 'rm -rf -- "$PKG"' EXIT
	make -C src DESTDIR="$PKG" install-binSCRIPTS
	sh "$RECIPE/test-log-merge.sh" "$PKG/usr/bin/strace-log-merge"
)
package() { make DESTDIR="$PKG" install; }
