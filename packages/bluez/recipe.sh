name=bluez
version=5.88
release=3
summary="Bluetooth protocol stack: daemon, bluetoothctl and library"
url="https://www.bluez.org/"
license="GPL-2.0-or-later AND LGPL-2.1-or-later"
sources=("https://cdn.kernel.org/pub/linux/bluetooth/bluez-$version.tar.xz" bluetooth)
sha256=("6952c39eb5f8b0ee712cc50ab3bcff03be17c410dd97ca640f4849d9a1653ba3")
depends=(musl glib dbus eudev readline bash coreutils sed andesite-base)
makedepends=(pkgconf linux-headers)
conffiles=(/etc/bluetooth/main.conf)

build() {
	# File transfer (obexd) needs libical; the manual pages need docutils.
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin \
		--libexecdir=/usr/lib --enable-library --enable-client --enable-udev --enable-sixaxis --enable-tools \
		--disable-static --disable-systemd --disable-obex --disable-cups --disable-manpages --disable-datafiles \
		--with-dbusconfdir=/usr/share --with-dbussystembusdir=/usr/share/dbus-1/system-services \
		--with-udevdir=/usr/lib/udev
	make
}

package() {
	make DESTDIR="$PKG" install
	install -Dm 644 src/bluetooth.conf "$PKG/usr/share/dbus-1/system.d/bluetooth.conf"
	install -Dm 644 src/main.conf "$PKG/etc/bluetooth/main.conf"
	# Adapters are on after boot, as people expect; the desktop remembers when they are turned off.
	sed -i 's/^#*AutoEnable=.*/AutoEnable=true/' "$PKG/etc/bluetooth/main.conf"
	install -Dm 644 "$SRC/bluetooth" "$PKG/usr/lib/dinit.d/bluetooth"
	install -d -m 700 "$PKG/var/lib/bluetooth"
}
