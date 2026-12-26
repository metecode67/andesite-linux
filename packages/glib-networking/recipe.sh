name=glib-networking
version=2.90.1
release=1
summary="TLS for GLib programs, on OpenSSL"
url="https://gitlab.gnome.org/GNOME/glib-networking"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/glib-networking/${version%.*}/glib-networking-$version.tar.xz")
sha256=("ea95636590098355a05e3027579dba1a9a950b05e456b2488ea03d82e4b6c18a")
depends=(glib openssl ca-certificates)
makedepends=(meson gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dgnutls=disabled -Dopenssl=enabled -Dlibproxy=disabled -Dgnome_proxy=disabled -Denvironment_proxy=enabled -Dinstalled_tests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
