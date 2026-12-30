name=gtk3
version=3.24.52
release=1
summary="GTK 3, for programs that have not moved to GTK 4"
url="https://www.gtk.org/"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/gtk/${version%.*}/gtk-$version.tar.xz")
sha256=("80931fa472a77b9a164f6740e3c0b444fac6770054632d35a7ff9d679e5e7b9f")
depends=(at-spi2-core glib cairo pango gdk-pixbuf libepoxy harfbuzz fribidi fontconfig wayland libxkbcommon
	gsettings-desktop-schemas hicolor-icon-theme shared-mime-info)
makedepends=(meson wayland-protocols gettext gobject-introspection gobject-girs)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dx11_backend=false -Dwayland_backend=true -Dintrospection=true -Dprint_backends=file -Dcolord=no \
		-Dbuiltin_immodules=wayland -Ddemos=false -Dexamples=false -Dtests=false -Dman=false -Dgtk_doc=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# 12 MB that only a library on top of GTK 3 would need to be built.
	rm -r "$PKG/usr/share/gir-1.0"
}
