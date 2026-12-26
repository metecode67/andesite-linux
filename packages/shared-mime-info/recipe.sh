name=shared-mime-info
version=2.4
release=1
summary="Database of file types"
url="https://www.freedesktop.org/wiki/Software/shared-mime-info/"
license="GPL-2.0-or-later"
sources=("shared-mime-info-$version.tar.gz::https://gitlab.freedesktop.org/xdg/shared-mime-info/-/archive/$version/shared-mime-info-$version.tar.gz")
sha256=("531291d0387eb94e16e775d7e73788d06d2b2fdd8cd2ac6b6b15287593b6a2de")
depends=(glib libxml2 gcc-libs)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dupdate-mimedb=false -Dbuild-tools=true -Dbuild-tests=false -Dbuild-translations=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/mime-database.trigger" "$PKG/usr/lib/quarry/triggers/mime-database"
}
