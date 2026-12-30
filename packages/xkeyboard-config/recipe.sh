name=xkeyboard-config
version=2.49
release=1
summary="Keyboard layout database"
url="https://www.freedesktop.org/wiki/Software/XKeyboardConfig/"
license="MIT"
sources=("xkeyboard-config-$version.tar.gz::https://gitlab.freedesktop.org/xkeyboard-config/xkeyboard-config/-/archive/xkeyboard-config-$version/xkeyboard-config-xkeyboard-config-$version.tar.gz")
sha256=("content:e8c18ffbe11975825fcecdbccd53b62eb5f6217552968ea7b9a0d5aff734fcb6")
depends=()
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
