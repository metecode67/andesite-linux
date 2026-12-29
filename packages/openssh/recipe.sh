name=openssh
version=10.6p2
release=1
summary="SSH client, server and tools"
url="https://www.openssh.com/portable.html"
license="BSD-2-Clause"
sources=("https://cdn.openbsd.org/pub/OpenBSD/OpenSSH/portable/openssh-$version.tar.gz" sshd sshd-keys)
sha256=("9ae44872090cf2f06b3cf9ff147e7f16f309671340763ed2f99248398ae29d5b")
depends=(musl openssl zlib andesite-base)
makedepends=(linux-headers)
conffiles=(/etc/ssh/moduli /etc/ssh/ssh_config /etc/ssh/sshd_config)

build() {
	./configure --prefix=/usr --sysconfdir=/etc/ssh --sbindir=/usr/bin --libexecdir=/usr/lib/openssh \
		--with-pid-dir=/run --with-privsep-path=/var/empty --with-privsep-user=sshd \
		--with-default-path=/usr/bin --disable-lastlog --disable-strip \
		--without-pam --with-mantype=doc --disable-utmp --disable-wtmp
	make
}

package() {
	make DESTDIR="$PKG" install-nokeys
	install -Dm 755 contrib/ssh-copy-id "$PKG/usr/bin/ssh-copy-id"
	install -Dm 644 contrib/ssh-copy-id.1 "$PKG/usr/share/man/man1/ssh-copy-id.1"
	install -Dm 644 "$SRC/sshd" "$PKG/usr/lib/dinit.d/sshd"
	install -Dm 644 "$SRC/sshd-keys" "$PKG/usr/lib/dinit.d/sshd-keys"
	install -d -m 755 "$PKG/var/empty"
}
