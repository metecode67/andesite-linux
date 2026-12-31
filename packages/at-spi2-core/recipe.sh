name=at-spi2-core
version=2.62.2
release=1
summary="Accessibility bus, which screen readers read programs through, and ATK"
url="https://gitlab.gnome.org/GNOME/at-spi2-core"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/at-spi2-core/${version%.*}/at-spi2-core-$version.tar.xz")
sha256=("7ce81820ddf873b8d930177e0790f730f60d22d8e0acee9ba8f75d8202598de3")
depends=(dbus glib libxml2)
makedepends=(meson gettext gobject-introspection gobject-girs)

build() {
	# Both services start when a program asks the session bus for them.
	meson setup build --prefix=/usr --libdir=lib --libexecdir=lib/at-spi2-core --sysconfdir=/etc --localstatedir=/var \
		--sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=enabled -Dx11=disabled -Duse_systemd=false -Ddefault_bus=dbus-daemon \
		-Ddbus_daemon=/usr/bin/dbus-daemon -Dgtk2_atk_adaptor=false -Ddocs=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# These start both for a GNOME session.
	rm -rf "$PKG/etc/xdg" "$PKG/usr/lib/systemd" "$PKG/usr/lib/gnome-settings-daemon-3.0"
}
