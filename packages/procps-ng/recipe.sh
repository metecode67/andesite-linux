name=procps-ng
version=4.0.8
release=2
summary="ps, top, free, vmstat, sysctl and friends"
url="https://gitlab.com/procps-ng/procps"
license="GPL-2.0-or-later AND LGPL-2.1-or-later"
sources=("procps-ng-$version.tar.xz::https://sourceforge.net/projects/procps-ng/files/Production/procps-ng-$version.tar.xz/download")
sha256=("a809a371a568a35d7d827ab585061e0cea344b2967c3af864cfd3d3ba3c2d0b3")
depends=(musl ncurses bash)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --libdir=/usr/lib --sbindir=/usr/bin \
		--disable-static --disable-nls --disable-kill --without-systemd --enable-watch8bit
	make
}
package() {
	make DESTDIR="$PKG" install
	rm -rf "$PKG/usr/share/doc"
}
