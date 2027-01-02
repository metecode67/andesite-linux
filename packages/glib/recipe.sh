name=glib
version=2.90.3
release=3
summary="Core application building blocks"
url="https://www.gtk.org/"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/glib/${version%.*}/glib-$version.tar.xz")
sha256=("03210c169b2e5f122fd7e12070c7423f4fbf9139cecdeb9c6a11ef4d46773574")
depends=(pcre2 libffi zlib util-linux-libs bash coreutils grep sed python)
makedepends=(util-linux meson python-packaging)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=disabled -Dselinux=disabled -Dsysprof=disabled -Dman-pages=disabled -Ddocumentation=false -Dtests=false -Dglib_debug=disabled -Dnls=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/glib-schemas.trigger" "$PKG/usr/lib/quarry/triggers/glib-schemas"
	mkdir -p "$PKG/usr/lib/gio/modules"
	install -Dm644 "$RECIPE/gio-modules.trigger" "$PKG/usr/lib/quarry/triggers/gio-modules"
}
