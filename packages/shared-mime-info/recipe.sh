name=shared-mime-info
version=2.5.1
release=2
summary="Database of file types"
url="https://www.freedesktop.org/wiki/Software/shared-mime-info/"
license="GPL-2.0-or-later"
sources=("shared-mime-info-$version.tar.gz::https://gitlab.freedesktop.org/xdg/shared-mime-info/-/archive/$version/shared-mime-info-$version.tar.gz")
sha256=("content:f370325219006e0c9e4de430e28478493f3dbc30eeac1cab528d64353b399a33")
depends=(glib libxml2 gcc-libs)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dupdate-mimedb=false -Dbuild-tools=true -Dbuild-tests=false -Dbuild-translations=false -Dbuild-spec=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/mime-database.trigger" "$PKG/usr/lib/quarry/triggers/mime-database"
}
