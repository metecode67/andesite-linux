name=quarry-debian
version=1.0
release=15
summary="Programs from Debian, and AppImages"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
# The public keys that Debian and Ubuntu sign their archives with, from Debian's own packages.
sources=("tree::src/debian"
	"https://deb.debian.org/debian/pool/main/d/debian-archive-keyring/debian-archive-keyring_2025.1_all.deb"
	"https://deb.debian.org/debian/pool/main/u/ubuntu-keyring/ubuntu-keyring_2023.11.28.1-0.2_all.deb"
	debian.repo quarry-debian.conf trigger andesite-appimage.desktop andesite-electron)
sha256=("9ea7778e443144ca490668737a8ab22dd3e748bb99e805e22ec055abeb3c7fac"
	"b2e7ed48431bf9e7978ae810bbdaf253093570d6e3f864e575b7c13554b81174")
depends=(quarry python gpgv curl zstd squashfs-tools ca-certificates which andesite-base)
conffiles=(/etc/quarry-debian.conf /etc/quarry.d/debian.repo)

package() {
	local lib="$PKG/usr/lib/quarry/debian" keys="$PKG/usr/share/quarry-debian" deb
	install -d "$lib" "$keys" "$PKG/usr/bin" "$PKG/usr/lib/ssl"
	install -m 644 ./*.py "$lib/"
	chmod 755 "$lib/helper.py" "$lib/command.py" "$lib/appimage.py"
	ln -s ../lib/quarry/debian/command.py "$PKG/usr/bin/quarry-debian"
	ln -s ../lib/quarry/debian/appimage.py "$PKG/usr/bin/andesite-appimage"
	install -m 755 "$SRC/andesite-electron" "$PKG/usr/bin/"
	install -Dm 644 "$SRC/andesite-appimage.desktop" "$PKG/usr/share/applications/andesite-appimage.desktop"
	for deb in debian-archive-keyring_2025.1_all.deb ubuntu-keyring_2023.11.28.1-0.2_all.deb; do
		ar p "$SRC/$deb" data.tar.xz | tar -xJ -C "$keys" --strip-components=4 --wildcards \
			'./usr/share/keyrings/*-archive-keyring.pgp' './usr/share/keyrings/*-archive-keyring.gpg' 2>/dev/null || true
	done
	# Debian names them .pgp, with a link from the older name, or .gpg
	[ -f "$keys/debian-archive-keyring.pgp" ] || mv "$keys/debian-archive-keyring.gpg" "$keys/debian-archive-keyring.pgp"
	[ -f "$keys/ubuntu-archive-keyring.gpg" ] || mv "$keys/ubuntu-archive-keyring.pgp" "$keys/ubuntu-archive-keyring.gpg"
	find "$keys" -type l -delete
	install -Dm 644 "$SRC/debian.repo" "$PKG/etc/quarry.d/debian.repo"
	install -Dm 644 "$SRC/quarry-debian.conf" "$PKG/etc/quarry-debian.conf"
	install -Dm 644 "$SRC/trigger" "$PKG/usr/lib/quarry/triggers/quarry-debian"
	# Debian's OpenSSL looks for certificates here, and some of its games are started from /usr/games
	ln -s /etc/ssl/certs "$PKG/usr/lib/ssl/certs"
	ln -s /etc/ssl/certs/ca-certificates.crt "$PKG/usr/lib/ssl/cert.pem"
	ln -s /etc/ssl/openssl.cnf "$PKG/usr/lib/ssl/openssl.cnf"
	ln -s bin "$PKG/usr/games"
}
