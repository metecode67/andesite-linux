name=psmisc
version=23.7
release=1
summary="fuser, killall and pstree"
url="https://gitlab.com/psmisc/psmisc"
license="GPL-2.0-or-later"
sources=("psmisc-$version.tar.xz::https://sourceforge.net/projects/psmisc/files/psmisc/psmisc-$version.tar.xz/download")
sha256=("58c55d9c1402474065adae669511c191de374b0871eec781239ab400b907c327")
depends=(musl ncurses)

build() {
	# written before C23, the default of GCC 16
	CFLAGS+=" -std=gnu17"
	./configure --prefix=/usr --disable-nls
	make
}
package() { make DESTDIR="$PKG" install; }
