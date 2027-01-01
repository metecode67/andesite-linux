name=nftables
version=1.1.7
release=4
summary="Firewall: packet filtering and classification"
url="https://netfilter.org/projects/nftables/"
license="GPL-2.0-only"
sources=("https://www.netfilter.org/pub/nftables/nftables-$version.tar.xz" nftables.conf nftables.service)
sha256=("a6fbf060d8d4fff001517a2b94f356bb4366bfbf0ba366366f9d27cc38caa58f")
depends=(musl libmnl libnftnl gmp readline andesite-base)
makedepends=(pkgconf flex bison linux-headers)
conffiles=(/etc/nftables.conf)
# The firewall is opt-in until fresh live/installed guest networking is verified.
# Package installation and upgrades must not change service enablement.

build() {
	./configure --prefix=/usr --sysconfdir=/etc --libdir=/usr/lib --sbindir=/usr/bin \
		--disable-static --with-cli=readline --without-json --without-xtables
	make
}

package() {
	make DESTDIR="$PKG" install
	install -Dm 644 "$SRC/nftables.conf" "$PKG/etc/nftables.conf"
	install -Dm 644 "$SRC/nftables.service" "$PKG/usr/lib/dinit.d/nftables"
	# Example rule sets, not configuration.
	if [ -d "$PKG/etc/nftables" ]; then
		mkdir -p "$PKG/usr/share/doc/nftables"
		mv "$PKG/etc/nftables" "$PKG/usr/share/doc/nftables/sets"
	fi
}
