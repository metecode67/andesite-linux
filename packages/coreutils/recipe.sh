name=coreutils
version=9.13
release=2
summary="Basic file, text and shell utilities"
url="https://www.gnu.org/software/coreutils/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/coreutils/coreutils-$version.tar.xz")
sha256=("10eecd69e248a3c78c8103acbedb28eaa40e8d411f0f2bc779ba1c016daa78f9")
depends=(musl gmp)

build() {
	# kill comes from util-linux, uptime from procps-ng
	./configure --prefix=/usr --libexecdir=/usr/lib --disable-nls \
		--enable-no-install-program=kill,uptime --without-selinux --without-openssl
	make
}
# Two tests fail for what the build root is: test-servent wants an /etc/services, and in split/line-bytes
# the shell itself does not start under the memory limit that was measured for split.
check() {
	local rc=0
	# chroot-credentials expects root to be in a supplementary group.
	src/chroot --skip-chdir --groups=0 / make NON_ROOT_USERNAME=nobody check-root || rc=1
	chown -R nobody .
	src/chroot --skip-chdir --userspec=65534:65534 / env HOME=/tmp \
		make -k check XFAIL_TESTS="tests/split/line-bytes.sh test-servent" || rc=1
	return $rc
}
package() { make DESTDIR="$PKG" install; }
