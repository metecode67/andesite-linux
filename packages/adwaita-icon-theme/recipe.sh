name=adwaita-icon-theme
version=51.0
release=2
summary="Icon theme of GTK programs"
url="https://gitlab.gnome.org/GNOME/adwaita-icon-theme"
license="LGPL-3.0-only OR CC-BY-SA-3.0"
sources=("https://download.gnome.org/sources/adwaita-icon-theme/${version%.*}/adwaita-icon-theme-$version.tar.xz")
sha256=("ba561cf3c96305a47179fa5605856ad695c9238ea07f7093aebd9ba80c4e323b")
depends=(hicolor-icon-theme librsvg)
makedepends=(meson gtk4)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
