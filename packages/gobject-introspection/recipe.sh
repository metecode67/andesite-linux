name=gobject-introspection
version=1.86.0
release=1
summary="Describes C libraries so that other languages can call them"
url="https://gi.readthedocs.io/"
license="LGPL-2.0-or-later AND GPL-2.0-or-later"
sources=("https://download.gnome.org/sources/gobject-introspection/${version%.*}/gobject-introspection-$version.tar.xz")
sha256=("920d1a3fcedeadc32acff95c2e203b319039dd4b4a08dd1a2dfd283d19c0b9ae")
# The scanner is a Python program that compiles and runs a small C program.
depends=(glib libffi python python-setuptools gobject-introspection-data)
makedepends=(meson bison flex)
subpackages=(gobject-introspection-data)

summary_gobject_introspection_data="Descriptions of cairo, D-Bus and other plain C libraries"
depends_gobject_introspection_data=()

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dcairo=disabled -Ddoctool=disabled -Dtests=false
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }

package_gobject_introspection_data() {
	mkdir -p "$SUBPKG/usr/lib" "$SUBPKG/usr/share"
	mv "$PKG/usr/lib/girepository-1.0" "$SUBPKG/usr/lib/"
	mv "$PKG/usr/share/gir-1.0" "$SUBPKG/usr/share/"
	# Of the scanner's own library, which programs replaced by the one in GLib
	mkdir -p "$PKG/usr/lib/girepository-1.0" "$PKG/usr/share/gir-1.0"
	mv "$SUBPKG"/usr/lib/girepository-1.0/GIRepository-2.0.typelib "$PKG/usr/lib/girepository-1.0/"
	mv "$SUBPKG"/usr/share/gir-1.0/GIRepository-2.0.gir "$PKG/usr/share/gir-1.0/"
}
