name=libvorbis
version=1.3.7
release=1
summary="Vorbis audio codec"
url="https://xiph.org/vorbis/"
license="BSD-3-Clause"
sources=("https://downloads.xiph.org/releases/vorbis/libvorbis-$version.tar.xz")
sha256=("b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b")
depends=(libogg)

build() { CFLAGS+=" -std=gnu17" ./configure --prefix=/usr --libdir=/usr/lib --disable-static && make -j"$JOBS"; }

package() { make DESTDIR="$PKG" install; }
