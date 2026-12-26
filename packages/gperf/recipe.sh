name=gperf
version=3.3
release=1
summary="Perfect hash function generator"
url="https://www.gnu.org/software/gperf/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/gperf/gperf-$version.tar.gz")
sha256=("fd87e0aba7e43ae054837afd6cd4db03a3f2693deb3619085e6ed9d8d9604ad8")
depends=(musl gcc-libs)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
