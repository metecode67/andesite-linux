name=nasm
version=3.02
release=1
summary="x86 assembler"
url="https://www.nasm.us/"
license="BSD-2-Clause"
sources=("https://www.nasm.us/pub/nasm/releasebuilds/$version/nasm-$version.tar.xz")
sha256=("87336eba53b4acfe917424ab5d500d2b0054d9f5148d35c2273ccf2cfb712f0d")
depends=(musl zlib)

# Its compiler.h does not compile as C23 with <stdbool.h>.
build() {
	pa_cv_CFLAGS__std_c23=no ./configure --prefix=/usr
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
