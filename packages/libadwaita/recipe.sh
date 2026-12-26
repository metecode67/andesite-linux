name=libadwaita
version=1.10.0
release=1
summary="Building blocks for modern GTK programs"
url="https://gitlab.gnome.org/GNOME/libadwaita"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/libadwaita/${version%.*}/libadwaita-$version.tar.xz")
sha256=("b1bf56239269d101a6391ad4553c910eff9cc6170b803916405477ef60a66c84")
depends=(gtk4 fribidi adwaita-icon-theme)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=disabled -Dvapi=false -Dtests=false -Dexamples=false -Ddocumentation=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
