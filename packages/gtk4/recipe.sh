name=gtk4
version=4.24.2
release=4
summary="GTK 4, toolkit for graphical programs"
url="https://www.gtk.org/"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/gtk/${version%.*}/gtk-$version.tar.xz")
sha256=("05561abc25d1b1400136bf79ab68830cb4b053d1922ae97e551b3f19755bf3cb")
depends=(bash glib cairo pango gdk-pixbuf graphene libepoxy harfbuzz fribidi fontconfig wayland libxkbcommon libpng libjpeg-turbo libtiff mesa gsettings-desktop-schemas hicolor-icon-theme shared-mime-info)
makedepends=(meson wayland-protocols gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dx11-backend=false -Dwayland-backend=true -Dmedia-gstreamer=disabled -Dprint-cups=disabled -Dvulkan=disabled -Dintrospection=disabled -Dbuild-demos=false -Dbuild-testsuite=false -Dbuild-examples=false -Dbuild-tests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/icon-cache.trigger" "$PKG/usr/lib/quarry/triggers/icon-cache"
	install -Dm644 "$RECIPE/adwaita-icon-cache.trigger" "$PKG/usr/lib/quarry/triggers/adwaita-icon-cache"
	install -Dm755 "$RECIPE/gtk4-theme-cache-if-present" "$PKG/usr/lib/andesite/gtk4-theme-cache-if-present"
}
