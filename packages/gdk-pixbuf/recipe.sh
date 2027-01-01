name=gdk-pixbuf
version=2.44.8
release=2
summary="Image loading library"
url="https://gitlab.gnome.org/GNOME/gdk-pixbuf"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/gdk-pixbuf/${version%.*}/gdk-pixbuf-$version.tar.xz")
sha256=("919f529512961a12e81cd4b4b466a48c3933469e7f9a310c6513cd4fb252ba3c")
depends=(glib libpng libjpeg-turbo libtiff shared-mime-info)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dglycin=disabled -Dbuiltin_loaders=all -Dpng=enabled -Djpeg=enabled -Dtiff=enabled -Dgif=enabled -Dothers=enabled -Ddocumentation=false -Dintrospection=disabled -Dman=false -Dtests=false -Dinstalled_tests=false -Dthumbnailer=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/pixbuf-loaders.trigger" "$PKG/usr/lib/quarry/triggers/pixbuf-loaders"
}
