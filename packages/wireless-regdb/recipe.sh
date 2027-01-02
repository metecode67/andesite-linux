name=wireless-regdb
version=2026.12.31
release=2
summary="Radio regulations of each country, for the kernel"
url="https://wireless.wiki.kernel.org/en/developers/Regulatory"
license="ISC"
sources=("https://cdn.kernel.org/pub/software/network/wireless-regdb/wireless-regdb-$version.tar.xz")
sha256=("f50758d19d5659f60a85a614e6681b2b8d09ef3db2f65e14979d3713db5afb6e")

package() {
	# The signed database exactly as published; the kernel checks the signature.
	install -Dm 644 -t "$PKG/usr/lib/firmware" regulatory.db regulatory.db.p7s
	install -Dm 644 -t "$PKG/usr/share/man/man5" regulatory.db.5 regulatory.bin.5
}
