name=libavif
version=1.4.2
release=1
summary="AVIF images"
url="https://github.com/AOMediaCodec/libavif"
license="BSD-2-Clause"
sources=("libavif-$version.tar.gz::https://github.com/AOMediaCodec/libavif/archive/refs/tags/v$version.tar.gz")
sha256=("2b645287340ba5a631d268b551dc2d72bd73ac33335962dd36dcdb6d8366921d")
depends=(dav1d)
makedepends=(cmake ninja)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=ON -DAVIF_CODEC_DAV1D=SYSTEM -DAVIF_LIBYUV=OFF -DAVIF_LIBSHARPYUV=OFF \
		-DAVIF_BUILD_APPS=OFF -DAVIF_BUILD_TESTS=OFF -DAVIF_BUILD_GDK_PIXBUF=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
