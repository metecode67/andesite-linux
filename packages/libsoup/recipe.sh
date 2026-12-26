name=libsoup
version=3.6.6
release=1
summary="HTTP library of GNOME"
url="https://libsoup.gnome.org/"
license="LGPL-2.0-or-later"
sources=("https://download.gnome.org/sources/libsoup/${version%.*}/libsoup-$version.tar.xz")
sha256=("51ed0ae06f9d5a40f401ff459e2e5f652f9a510b7730e1359ee66d14d4872740")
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
