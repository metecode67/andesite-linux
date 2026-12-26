name=libcap
version=2.78
release=1
summary="POSIX capabilities library and tools"
url="https://sites.google.com/site/fullycapable/"
license="BSD-3-Clause OR GPL-2.0-only"
sources=("https://cdn.kernel.org/pub/linux/libs/security/linux-privs/libcap2/libcap-$version.tar.xz")
sha256=("0d621e562fd932ccf67b9660fb018e468a683d7b827541df27813228c996bb11")
depends=(musl)
makedepends=(linux-headers)

_make() {
	make prefix=/usr lib=lib sbin=bin GOLANG=no PAM_CAP=no CC=gcc BUILD_CC=gcc \
		COPTS="$CFLAGS" LDFLAGS="$LDFLAGS" RAISE_SETFCAP=no "$@"
}
build() { _make; }
package() { _make DESTDIR="$PKG" install; }
