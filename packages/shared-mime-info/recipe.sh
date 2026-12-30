name=shared-mime-info
version=2.4
release=1
summary="Database of file types"
url="https://www.freedesktop.org/wiki/Software/shared-mime-info/"
license="GPL-2.0-or-later"
sources=("shared-mime-info-$version.tar.gz::https://gitlab.freedesktop.org/xdg/shared-mime-info/-/archive/$version/shared-mime-info-$version.tar.gz")
sha256=("content:33946921d8d9e28e209be8141ab1115d28968600064c475591ac8c44a711b90e")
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
