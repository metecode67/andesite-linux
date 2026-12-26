name=pixman
version=0.46.4
release=1
summary="Pixel manipulation library"
url="http://www.pixman.org/"
license="MIT"
sources=("https://www.cairographics.org/releases/pixman-$version.tar.xz")
sha256=("a098c33924754ad43f981b740f6d576c70f9ed1006e12221b1845431ebce1239")
depends=(musl)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dgtk=disabled -Dlibpng=disabled -Dtests=disabled -Ddemos=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
