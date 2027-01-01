name=iproute2
version=7.4.0
release=2
summary="Network configuration and traffic control: ip, ss, tc, bridge"
url="https://wiki.linuxfoundation.org/networking/iproute2"
license="GPL-2.0-or-later"
sources=("https://cdn.kernel.org/pub/linux/utils/net/iproute2/iproute2-$version.tar.xz")
sha256=("4aeec92e1997e8a01ed67dd3677f243dd8c4342f972e82e7cd57dfdad92ec250")
depends=(musl libmnl libcap elfutils)
makedepends=(linux-headers pkgconf bison flex)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --color=auto
	# arpd wants Berkeley DB.
	sed -i '/^TARGETS/s/arpd//' misc/Makefile
	make CCOPTS="$CFLAGS" SHARED_LIBS=y
}

package() {
	make DESTDIR="$PKG" SBINDIR=/usr/bin CONF_USR_DIR=/usr/share/iproute2 install
	rm -f "$PKG/usr/share/man/man8/arpd.8"
	# routel is a Python script, and Python is not installed in the base system.
	rm -f "$PKG/usr/bin/routel" "$PKG/usr/share/man/man8/routel.8"
	rmdir -p "$PKG/var/lib/arpd" 2>/dev/null || true
}
