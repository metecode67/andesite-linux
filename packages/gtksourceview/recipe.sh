name=gtksourceview
version=5.22.1
release=2
summary="Text widget with syntax colours for GTK 4"
url="https://gitlab.gnome.org/GNOME/gtksourceview"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/gtksourceview/${version%.*}/gtksourceview-$version.tar.xz")
sha256=("b06b636c44e6bd6381ba7f9f737953492b1ef493ab2b18985426192001bcc2b3")
depends=(gtk4 glib libxml2 pcre2 fribidi fontconfig pango)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=disabled -Dvapi=false -Dbuild-testsuite=false -Dsysprof=false -Ddocumentation=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
