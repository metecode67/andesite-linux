name=oniguruma
version=6.9.10
release=2
summary="Regular expression library"
url="https://github.com/kkos/oniguruma"
license="BSD-2-Clause"
sources=("https://github.com/kkos/oniguruma/releases/download/v$version/onig-$version.tar.gz")
sha256=("2a5cfc5ae259e4e97f86b68dfffc152cdaffe94e2060b770cb827238d769fc05")
depends=(musl bash coreutils sed)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
