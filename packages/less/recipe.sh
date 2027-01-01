name=less
version=710
release=2
summary="Terminal pager"
url="https://www.greenwoodsoftware.com/less/"
license="GPL-3.0-or-later OR BSD-2-Clause"
sources=("https://www.greenwoodsoftware.com/less/less-$version.tar.gz")
sha256=("d1008fb78dcae1323ddab664bcb352a61f022b1b131bd8018548e021d975ec7a")
depends=(musl ncurses)
# Configure needs a terminal library even when buildall breaks a bootstrap cycle.
makedepends=(ncurses)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
package() { make DESTDIR="$PKG" install; }
