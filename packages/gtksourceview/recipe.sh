name=gtksourceview
version=5.20.0
release=1
summary="Text widget with syntax colours for GTK 4"
url="https://gitlab.gnome.org/GNOME/gtksourceview"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/gtksourceview/${version%.*}/gtksourceview-$version.tar.xz")
sha256=("e38bcd23f52b86eadf0fe4d8bde698e3a8ca102322b8b4cf1a51ac294a448c1b")
depends=(gtk4 glib libxml2 pcre2 fontconfig pango)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=disabled -Dvapi=false -Dbuild-testsuite=false -Dsysprof=false -Ddocumentation=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
