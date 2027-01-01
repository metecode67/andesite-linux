name=chrony
version=4.9
release=3
summary="NTP client and server: keeps the clock right"
url="https://chrony-project.org/"
license="GPL-2.0-only"
sources=("https://chrony-project.org/releases/chrony-$version.tar.gz" chrony.conf chronyd.service)
sha256=("4924c6f530105bcd5b9e9e33c48a2ae1bfd889222c8480bc41601110efc864d0")
# The shipped leapseclist is read at runtime, also on installs without base.
depends=(musl libcap readline andesite-base tzdata bash coreutils grep sed)
makedepends=(linux-headers pkgconf)
conffiles=(/etc/chrony.conf)

build() {
	# NTS needs GnuTLS or nettle, which nothing else here uses.
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --sbindir=/usr/bin \
		--chronyrundir=/run/chrony --chronyvardir=/var/lib/chrony --with-user=chrony \
		--with-sendmail=/usr/bin/sendmail --without-nss --without-gnutls --without-nettle --without-tomcrypt
	make
}

package() {
	make DESTDIR="$PKG" install
	install -Dm 644 "$SRC/chrony.conf" "$PKG/etc/chrony.conf"
	install -Dm 644 "$SRC/chronyd.service" "$PKG/usr/lib/dinit.d/chronyd"
	install -d -m 750 "$PKG/var/lib/chrony"
}

check() {
	# Resolve the table from the shipped configuration in the clean build root.
	local config list
	config=$(./chronyd -p -f "$SRC/chrony.conf") || return 1
	list=$(awk '$1 == "leapseclist" {print $2}' <<< "$config")
	test -s "$list"
}
