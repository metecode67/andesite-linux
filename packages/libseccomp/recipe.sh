name=libseccomp
version=2.6.2
release=1
summary="System call filter library"
url="https://github.com/seccomp/libseccomp"
license="LGPL-2.1-only"
sources=("https://github.com/seccomp/libseccomp/releases/download/v$version/libseccomp-$version.tar.gz")
sha256=("6b845d352c6d7887d8d134c43d86850d40f5dcee11ad1675c18197ae4d869d42")
depends=(musl)
makedepends=(gperf)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
