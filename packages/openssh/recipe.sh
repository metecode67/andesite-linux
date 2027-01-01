name=openssh
version=10.7p2
release=4
summary="SSH client, server and tools"
url="https://www.openssh.com/portable.html"
license="BSD-2-Clause"
sources=("https://cdn.openbsd.org/pub/OpenBSD/OpenSSH/portable/openssh-$version.tar.gz" sshd sshd-keys)
sha256=("16f91007ae0b9730bafaa2d5f2ecf085e03e815d2c4283c325b4bfbb20d12460")
depends=(musl openssl zlib bash coreutils grep sed andesite-base)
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
