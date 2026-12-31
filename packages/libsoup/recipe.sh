name=libsoup
version=3.8.2
release=1
summary="HTTP library of GNOME"
url="https://libsoup.gnome.org/"
license="LGPL-2.0-or-later"
sources=("https://download.gnome.org/sources/libsoup/${version%.*}/libsoup-$version.tar.xz")
sha256=("9e15633566bf262f052a7cd5b873538df83477b966ac5c7ca9705b2d0bad9570")
depends=(glib nghttp2 libpsl sqlite brotli zlib glib-networking)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dgssapi=disabled -Dntlm=disabled -Dbrotli=enabled -Dintrospection=disabled -Dvapi=disabled -Ddocs=disabled -Dtests=false -Dautobahn=disabled -Dsysprof=disabled -Dtls_check=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
