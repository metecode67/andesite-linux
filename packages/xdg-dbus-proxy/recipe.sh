name=xdg-dbus-proxy
version=0.1.9
release=1
summary="Filtering D-Bus proxy for sandboxes"
url="https://github.com/flatpak/xdg-dbus-proxy"
license="LGPL-2.1-or-later"
sources=("xdg-dbus-proxy-$version.tar.gz::https://github.com/flatpak/xdg-dbus-proxy/archive/refs/tags/$version.tar.gz")
sha256=("88e793b5f89a4ff55c7212d8f9cda38fcf8434614bd05669d4c6562622d63bdd")
depends=(glib)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dman=disabled -Dtests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
