name=gobject-typelibs
version=2.90.3
release=1
summary="Descriptions of GLib, HarfBuzz, Pango and GdkPixbuf for other languages"
url="https://gi.readthedocs.io/"
license="LGPL-2.1-or-later AND MIT"
# The libraries themselves are built without introspection: the scanner needs GLib,
# and the system gets by without Python and a second build of these. So they are built
# here once more, only for the descriptions. The versions are those of their recipes.
_harfbuzz=15.2.0 _pango=1.58.3 _pixbuf=2.44.8
sources=(
	"https://download.gnome.org/sources/glib/${version%.*}/glib-$version.tar.xz"
	"harfbuzz-$_harfbuzz.tar.gz::https://github.com/harfbuzz/harfbuzz/archive/refs/tags/$_harfbuzz.tar.gz"
	"https://download.gnome.org/sources/pango/${_pango%.*}/pango-$_pango.tar.xz"
	"https://download.gnome.org/sources/gdk-pixbuf/${_pixbuf%.*}/gdk-pixbuf-$_pixbuf.tar.xz"
)
sha256=(
	"03210c169b2e5f122fd7e12070c7423f4fbf9139cecdeb9c6a11ef4d46773574"
	"4e0a74d85b38a5ade5e4556e00d07fbfb9fa6b0ef24816949d46518fea89e2df"
	"bab2411e28bfa926997be9846761ca67f6eb333f57d3bd6ef27fc576f9a38aac"
	"919f529512961a12e81cd4b4b466a48c3933469e7f9a310c6513cd4fb252ba3c"
)
depends=(glib harfbuzz pango gdk-pixbuf gobject-introspection-data)
makedepends=(meson python-packaging util-linux gobject-introspection)
subpackages=(gobject-girs)

summary_gobject_girs="The same descriptions as text, to build others that refer to them"
depends_gobject_girs=(gobject-introspection-data)

# lib <pkg-config name> <version> <directory> <option>...: build one, and install it in
# a place of its own, where the next ones find its description but not the library
lib() {
	local module=$1 want=$2 have
	have=$(pkg-config --modversion "$module")
	if [ "$have" != "$want" ]; then
		echo "$module is $have; take the version and checksum of its recipe here instead of $want"
		return 1
	fi
	cd "$3"
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=enabled "${@:4}"
	ninja -C build -j"$JOBS"
	DESTDIR="$SRC/out" meson install -C build --no-rebuild
	cd "$SRC"
}

build() {
	export XDG_DATA_DIRS="$SRC/out/usr/share:/usr/share"
	lib glib-2.0 "$version" . -Dselinux=disabled -Dsysprof=disabled -Dman-pages=disabled -Ddocumentation=false \
		-Dtests=false -Dglib_debug=disabled -Dnls=disabled
	lib harfbuzz "$_harfbuzz" "harfbuzz-$_harfbuzz" -Dglib=enabled -Dgobject=enabled -Dfreetype=enabled -Dicu=disabled \
		-Dcairo=disabled -Dtests=disabled -Ddocs=disabled -Dbenchmark=disabled -Dutilities=disabled
	lib pango "$_pango" "pango-$_pango" -Dxft=disabled -Dlibthai=disabled -Dsysprof=disabled -Ddocumentation=false \
		-Dman-pages=false -Dbuild-testsuite=false -Dbuild-examples=false
	lib gdk-pixbuf-2.0 "$_pixbuf" "gdk-pixbuf-$_pixbuf" -Dglycin=disabled -Dbuiltin_loaders=all -Ddocumentation=false \
		-Dman=false -Dtests=false -Dinstalled_tests=false -Dthumbnailer=disabled
}

package() {
	cd "$SRC/out/usr"
	mkdir -p "$PKG/usr/lib" "$PKG/usr/share"
	cp -a lib/girepository-1.0 "$PKG/usr/lib/"
	cp -a share/gir-1.0 "$PKG/usr/share/"
	# The one library that the harfbuzz package does not have; its description names it.
	cp -a lib/libharfbuzz-gobject.so.0* "$PKG/usr/lib/"
}

package_gobject_girs() {
	mkdir -p "$SUBPKG/usr"
	mv "$PKG/usr/share" "$SUBPKG/usr/"
}
