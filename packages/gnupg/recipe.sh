name=gnupg
version=2.4.8
release=2
summary="OpenPGP encryption and signatures"
url="https://gnupg.org/"
license="GPL-3.0-or-later"
sources=("https://gnupg.org/ftp/gcrypt/gnupg/gnupg-$version.tar.bz2")
sha256=("b58c80d79b04d3243ff49c1c3fc6b5f83138eb3784689563bcdd060595318616")
subpackages=(gpgv)
depends=(gpgv libgcrypt libgpg-error libassuan libksba npth readline sqlite zlib bzip2 bash coreutils gawk findutils grep shadow)
makedepends=(pkgconf)
summary_gpgv="Checks OpenPGP signatures against a set of trusted keys"
depends_gpgv=(libgcrypt libgpg-error zlib bzip2)

build() {
	# No smart cards, LDAP or graphical password entry: gpg asks in the terminal with --pinentry-mode loopback.
	./configure --prefix=/usr --sbindir=/usr/bin --libdir=/usr/lib --libexecdir=/usr/lib/gnupg --sysconfdir=/etc \
		--disable-nls --disable-doc --disable-scdaemon --disable-tpm2d --disable-dirmngr --disable-gpgtar --disable-wks-tools \
		--disable-photo-viewers --disable-card-support --disable-ldap --disable-ntbtls --disable-gnutls
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }

package_gpgv() {
	install -d "$SUBPKG/usr/bin"
	mv "$PKG/usr/bin/gpgv" "$SUBPKG/usr/bin/"
}
