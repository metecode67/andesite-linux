name=util-linux
version=2.42.4
release=2
summary="Disk, file system, terminal and process utilities"
url="https://github.com/util-linux/util-linux"
license="GPL-2.0-or-later AND LGPL-2.1-or-later AND BSD-3-Clause"
sources=("https://cdn.kernel.org/pub/linux/utils/util-linux/v${version%.*}/util-linux-$version.tar.xz")
sha256=("fbd62a100ab7bb8746ba0661255c3c48185b1e9021507c624da01fbc696330ec")
depends=(musl ncurses readline zlib util-linux-libs file)
subpackages=(util-linux-libs)
summary_util_linux_libs="Shared libraries of util-linux: blkid, fdisk, mount, smartcols, uuid"
depends_util_linux_libs=(musl)

# su, login, chsh, vipw and nologin come from shadow. Without udev (which would
# be a dependency loop) lsblk and friends read sysfs and probe devices.
build() {
	./configure --prefix=/usr --libdir=/usr/lib --bindir=/usr/bin --sbindir=/usr/bin \
		--sysconfdir=/etc --localstatedir=/var --runstatedir=/run \
		--disable-static --disable-nls --disable-rpath \
		--disable-login --disable-su --disable-runuser --disable-nologin \
		--disable-chfn-chsh --disable-vipw --disable-newgrp --disable-write \
		--disable-liblastlog2 --disable-pam-lastlog2 --disable-uuidd \
		--disable-asciidoc --without-systemd --without-udev --without-python \
		--without-cap-ng --without-econf --with-ncursesw --with-readline
	make
}
package() {
	make DESTDIR="$PKG" install
	rm -rf "$PKG/usr/share/doc"
	chmod g-s "$PKG/usr/bin/wall"
}
package_util_linux_libs() {
	mkdir -p "$SUBPKG/usr/lib"
	mv "$PKG"/usr/lib/lib*.so* "$SUBPKG/usr/lib/"
	# The development files go along: gio-2.0.pc needs mount.pc, so everything built on GLib does too.
	mv "$PKG"/usr/lib/pkgconfig "$SUBPKG/usr/lib/"
	mv "$PKG"/usr/include "$SUBPKG/usr/"
}
