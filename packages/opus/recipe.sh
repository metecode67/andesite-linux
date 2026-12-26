name=opus
version=1.6.1
release=1
summary="Opus audio codec"
url="https://opus-codec.org/"
license="BSD-3-Clause"
sources=("https://downloads.xiph.org/releases/opus/opus-$version.tar.gz")
sha256=("6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1")
depends=(musl)

build() { ./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-doc --disable-extra-programs && make -j"$JOBS"; }

package() { make DESTDIR="$PKG" install; }
