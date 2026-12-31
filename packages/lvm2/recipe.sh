name=lvm2
version=2.03.44
release=3
summary="Device mapper library and dmsetup"
url="https://sourceware.org/lvm2/"
license="GPL-2.0-only AND LGPL-2.1-only"
sources=("https://sourceware.org/pub/lvm2/LVM2.$version.tgz")
sha256=("42f829927d2d459f5733fcdb38a5bf2455a8b84072193092450a9c69d6596eca")
depends=(musl eudev util-linux-libs)
makedepends=(util-linux pkgconf)
provides=(device-mapper)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib \
		--sbindir=/usr/bin --with-usrlibdir=/usr/lib --with-default-pid-dir=/run \
		--with-default-run-dir=/run/lvm --with-default-locking-dir=/run/lock/lvm \
		--with-udevdir=/usr/lib/udev/rules.d --enable-pkgconfig --enable-udev_rules --enable-udev_sync \
		--disable-selinux --disable-readline --disable-dmeventd
	make device-mapper
}

package() {
	# The upstream recursive install can build dmsetup from two make processes
	# at once. Serialize only installation to avoid racing on the same objects.
	make -j1 DESTDIR="$PKG" install_device-mapper
	chmod -R u+w "$PKG"
}
