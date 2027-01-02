name=iwd
version=3.12
release=3
summary="Wireless daemon with the interactive client iwctl"
url="https://iwd.wiki.kernel.org/"
license="LGPL-2.1-or-later"
sources=("https://cdn.kernel.org/pub/linux/network/wireless/iwd-$version.tar.xz" main.conf iwd.service)
sha256=("d89a5e45c7180170e19be828f9e944a768c593758094fc57a358d0e7c4cb1a49")
depends=(musl readline dbus wireless-regdb dhcpcd andesite-base)
makedepends=(pkgconf linux-headers)
conffiles=(/etc/iwd/main.conf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib \
		--libexecdir=/usr/lib/iwd --disable-systemd-service \
		--with-dbus-datadir=/usr/share --with-dbus-busdir=/usr/share/dbus-1/system-services
	make
}

package() {
	make DESTDIR="$PKG" install
	# There is no group netdev here; dbus-daemon would complain at every start.
	sed -i '/<policy group="netdev">/,/<\/policy>/d' "$PKG/usr/share/dbus-1/system.d/iwd-dbus.conf"
	install -Dm 644 "$SRC/main.conf" "$PKG/etc/iwd/main.conf"
	install -Dm 644 "$SRC/iwd.service" "$PKG/usr/lib/dinit.d/iwd"
	install -d -m 700 "$PKG/var/lib/iwd"
}
