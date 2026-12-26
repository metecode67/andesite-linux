name=xkeyboard-config
version=2.49
release=1
summary="Keyboard layout database"
url="https://www.freedesktop.org/wiki/Software/XKeyboardConfig/"
license="MIT"
sources=("xkeyboard-config-$version.tar.gz::https://gitlab.freedesktop.org/xkeyboard-config/xkeyboard-config/-/archive/xkeyboard-config-$version/xkeyboard-config-xkeyboard-config-$version.tar.gz")
sha256=("dea89e6bd28e227a69a73bc950f8104ffc4257bbb86709b176973d7acc4a263d")
depends=()
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
