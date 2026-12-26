name=coreutils
version=9.13
release=1
summary="Basic file, text and shell utilities"
url="https://www.gnu.org/software/coreutils/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/coreutils/coreutils-$version.tar.xz")
sha256=("10eecd69e248a3c78c8103acbedb28eaa40e8d411f0f2bc779ba1c016daa78f9")
depends=(musl)

build() {
	# kill comes from util-linux, uptime from procps-ng
	./configure --prefix=/usr --libexecdir=/usr/lib --disable-nls \
		--enable-no-install-program=kill,uptime --without-selinux --without-openssl
	make
}
check() { make NON_ROOT_USERNAME=nobody check-root; }
package() { make DESTDIR="$PKG" install; }
