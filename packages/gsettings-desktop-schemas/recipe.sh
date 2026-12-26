name=gsettings-desktop-schemas
version=51.0
release=1
summary="Desktop settings that GTK programs read"
url="https://gitlab.gnome.org/GNOME/gsettings-desktop-schemas"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/gsettings-desktop-schemas/${version%.*}/gsettings-desktop-schemas-$version.tar.xz")
sha256=("1e2419a5f21d26c324b28ae1c00e29e9175e8b596fff385a04c2172b36652226")
depends=(glib)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
