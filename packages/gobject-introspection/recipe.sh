name=gobject-introspection
version=1.86.0
release=2
summary="Describes C libraries so that other languages can call them"
url="https://gi.readthedocs.io/"
license="LGPL-2.0-or-later AND GPL-2.0-or-later"
sources=("https://download.gnome.org/sources/gobject-introspection/${version%.*}/gobject-introspection-$version.tar.xz")
sha256=("920d1a3fcedeadc32acff95c2e203b319039dd4b4a08dd1a2dfd283d19c0b9ae")
# The scanner calls pkg-config, preprocesses headers and compiles/runs a C program.
# Keep the compiler and pkgconf on the scanner, not the runtime-only GIR data.
depends=(glib libffi python python-setuptools gobject-introspection-data gcc pkgconf)
makedepends=(meson bison flex)
subpackages=(gobject-introspection-data)

summary_gobject_introspection_data="Descriptions of cairo, D-Bus and other plain C libraries"
depends_gobject_introspection_data=()

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dcairo=disabled -Ddoctool=disabled -Dtests=false
	ninja -C build -j"$JOBS"
}

# A native build already runs g-ir-scanner to generate the introspection data;
# make sure both tools it uses there are shipped as runtime dependencies, too.
check() {
	local dep
	for dep in gcc pkgconf; do
		if [[ " ${depends[*]} " != *" $dep "* ]]; then
			echo "g-ir-scanner needs $dep as a runtime dependency" >&2
			return 1
		fi
	done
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
