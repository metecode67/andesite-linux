name=wireless-regdb
version=2026.09.03
release=1
summary="Radio regulations of each country, for the kernel"
url="https://wireless.wiki.kernel.org/en/developers/Regulatory"
license="ISC"
sources=("https://cdn.kernel.org/pub/software/network/wireless-regdb/wireless-regdb-$version.tar.xz")
sha256=("b22e0901227b820cd1c280abe681a15b773a5103a5e10dc442e94ebb34cbf58d")

package() {
	# The signed database exactly as published; the kernel checks the signature.
	install -Dm 644 -t "$PKG/usr/lib/firmware" regulatory.db regulatory.db.p7s
	install -Dm 644 regulatory.db.5 "$PKG/usr/share/man/man5/regulatory.db.5"
}
