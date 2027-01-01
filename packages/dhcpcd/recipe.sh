name=dhcpcd
version=10.5.3
release=2
summary="DHCP and IPv6 autoconfiguration client"
url="https://roy.marples.name/projects/dhcpcd"
license="BSD-2-Clause"
sources=("https://github.com/NetworkConfiguration/dhcpcd/releases/download/v$version/dhcpcd-$version.tar.xz" dhcpcd.service)
sha256=("d6ed68a8ab4abe8759c5ec35545d2b3e4abbb9bf3c184d2c7a88eb4cac887fe1")
depends=(musl andesite-base bash coreutils grep sed)
makedepends=(linux-headers)
conffiles=(/etc/dhcpcd.conf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --sbindir=/usr/bin --libdir=/usr/lib \
		--libexecdir=/usr/lib/dhcpcd --dbdir=/var/lib/dhcpcd --rundir=/run/dhcpcd \
		--privsepuser=dhcpcd --without-udev
	make
}

package() {
	make DESTDIR="$PKG" install
	install -d -m 700 "$PKG/var/lib/dhcpcd"
	install -Dm 644 "$SRC/dhcpcd.service" "$PKG/usr/lib/dinit.d/dhcpcd"
}
