name=eudev
version=3.3.2
release=4
summary="Device manager: udevd, udevadm and libudev"
url="https://github.com/eudev-project/eudev"
license="GPL-2.0-only AND GPL-2.0-or-later AND LGPL-2.1-or-later"
sources=("https://github.com/eudev-project/eudev/releases/download/v$version/eudev-$version.tar.gz")
sha256=("ccd413076d331ca0e59a33e6f0e1613fba117af7d8a27d34530e88825ba24579")
depends=(musl kmod util-linux-libs andesite-base coreutils)
makedepends=(util-linux gperf pkgconf)
provides=(libudev udev)
conffiles=(/etc/udev/udev.conf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib \
		--sbindir=/usr/bin --with-rootprefix= --with-rootlibdir=/usr/lib --with-rootlibexecdir=/usr/lib/udev \
		--with-rootrundir=/run --enable-manpages --enable-hwdb --enable-kmod --enable-blkid \
		--disable-selinux --disable-static --disable-mtd_probe
	make
}

package() {
	make DESTDIR="$PKG" install
	# The hardware database, compiled. "udevadm hwdb --update" makes one with
	# local additions in /etc/udev.
	LD_LIBRARY_PATH="$PWD/src/libudev/.libs" "$PKG/usr/bin/udevadm" hwdb --update --usr --root="$PKG"
	install -Dm 644 "$RECIPE/udevd" "$PKG/usr/lib/dinit.d/udevd"
	install -Dm 644 "$RECIPE/80-andesite.rules" "$PKG/usr/lib/udev/rules.d/80-andesite.rules"
}
