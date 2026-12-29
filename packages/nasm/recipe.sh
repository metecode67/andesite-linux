name=nasm
version=3.01
release=1
summary="x86 assembler"
url="https://www.nasm.us/"
license="BSD-2-Clause"
sources=("https://www.nasm.us/pub/nasm/releasebuilds/$version/nasm-$version.tar.xz")
sha256=("b7324cbe86e767b65f26f467ed8b12ad80e124e3ccb89076855c98e43a9eddd4")
depends=(musl zlib)

# Its compiler.h does not compile as C23 with <stdbool.h>.
build() {
	pa_cv_CFLAGS__std_c23=no ./configure --prefix=/usr
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
