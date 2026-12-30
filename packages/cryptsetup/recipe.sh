name=cryptsetup
version=2.8.9
release=1
summary="Encrypted disks with LUKS and dm-crypt"
url="https://gitlab.com/cryptsetup/cryptsetup"
license="GPL-2.0-or-later WITH cryptsetup-OpenSSL-exception"
sources=("https://cdn.kernel.org/pub/linux/utils/cryptsetup/v${version%.*}/cryptsetup-$version.tar.xz")
sha256=("8667085a4f59174928948b501b4a2a68f7f1cce1cfe46170b8f40fa6534742b3")
depends=(musl lvm2 popt json-c openssl util-linux-libs)
makedepends=(util-linux pkgconf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib \
		--sbindir=/usr/bin --with-crypto_backend=openssl --disable-ssh-token --disable-asciidoc \
		--disable-nls --disable-static --with-tmpfilesdir=/usr/lib/tmpfiles.d
	make
}

package() { make DESTDIR="$PKG" install; }
