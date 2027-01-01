name=e2fsprogs
version=1.47.4
release=5
summary="Tools for ext2, ext3 and ext4 file systems"
url="https://e2fsprogs.sourceforge.net/"
license="GPL-2.0-only AND LGPL-2.0-only AND MIT AND BSD-3-Clause"
sources=("https://cdn.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v$version/e2fsprogs-$version.tar.xz")
sha256=("fd5bf388cbdbe006a3d3b318d983b2948382440acc85a87f1e7d108653e8db0b")
depends=(musl util-linux-libs bash coreutils gawk grep sed util-linux eudev)
makedepends=(pkgconf)
conffiles=(/etc/e2scrub.conf /etc/mke2fs.conf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib \
		--sbindir=/usr/bin --with-root-prefix= --enable-elf-shlibs --disable-libblkid --disable-libuuid \
		--disable-uuidd --disable-fsck --disable-nls --with-udev-rules-dir=no --with-crond-dir=no \
		--with-systemd-unit-dir=no
	make
}

check() {
	make check
	sh "$RECIPE/test-e2image-output.sh" "$PWD/misc/e2image" "$PWD/tests/i_qcow/image1024.orig.bz2"
}

package() {
	make DESTDIR="$PKG" install install-libs
	rm -f "${PKG:?}"/usr/lib/lib{com_err,e2p,ext2fs,ss}.a
}
