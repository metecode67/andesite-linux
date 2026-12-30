name=openssl
# The 3.5 series is the long-term support release (until April 2030).
version=3.5.10
release=1
summary="TLS and cryptography library and tools"
url="https://www.openssl.org/"
license="Apache-2.0"
sources=("https://github.com/openssl/openssl/releases/download/openssl-$version/openssl-$version.tar.gz")
sha256=("809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03")
depends=(musl)
makedepends=(perl linux-headers)
conffiles=(/etc/ssl/openssl.cnf)

build() {
	./Configure linux-x86_64 --prefix=/usr --libdir=lib --openssldir=/etc/ssl \
		shared no-ssl3 no-weak-ssl-ciphers no-comp enable-ktls enable-ec_nistp_64_gcc_128 \
		$CFLAGS $LDFLAGS
	make
}

check() {
	local skip=
	[ -e /proc/net/if_inet6 ] || skip=-test_bio_dgram # opens an IPv6 socket
	make test HARNESS_JOBS="$JOBS" TESTS="$skip"
}

package() {
	make DESTDIR="$PKG" install_sw install_ssldirs install_man_docs
	# Obsolete perl scripts; "openssl ca" and "openssl rehash" do the same.
	rm -f "$PKG"/etc/ssl/*.dist "$PKG"/etc/ssl/ct_log_list.cnf "$PKG"/usr/bin/c_rehash "$PKG"/etc/ssl/misc/*
	rmdir "$PKG/etc/ssl/misc"
}
