name=strace
version=7.4
release=1
summary="Traces system calls"
url="https://strace.io/"
license="LGPL-2.1-or-later AND GPL-2.0-or-later"
sources=("https://github.com/strace/strace/releases/download/v$version/strace-$version.tar.xz")
sha256=("0f25f761009ddf1da342570ee30ebcda48306a30a88c3689aa99f7ee8f4ec2b4")
depends=(musl ncurses)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --enable-mpers=no
	make
}
package() { make DESTDIR="$PKG" install; }
