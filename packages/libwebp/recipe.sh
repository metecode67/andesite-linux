name=libwebp
version=1.6.0
release=2
summary="WebP image codec"
url="https://developers.google.com/speed/webp"
license="BSD-3-Clause"
sources=("libwebp-$version.tar.gz::https://github.com/webmproject/libwebp/archive/refs/tags/v$version.tar.gz")
sha256=("93a852c2b3efafee3723efd4636de855b46f9fe1efddd607e1f42f60fc8f2136")
depends=(musl)
# The image tools are disabled below, so upstream never probes PNG or JPEG.
makedepends=(cmake ninja)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
		-DBUILD_SHARED_LIBS=ON -DWEBP_BUILD_ANIM_UTILS=OFF -DWEBP_BUILD_GIF2WEBP=OFF -DWEBP_BUILD_IMG2WEBP=OFF \
		-DWEBP_BUILD_VWEBP=OFF -DWEBP_BUILD_WEBPINFO=OFF -DWEBP_BUILD_WEBPMUX=OFF -DWEBP_BUILD_EXTRAS=OFF \
		-DWEBP_BUILD_CWEBP=OFF -DWEBP_BUILD_DWEBP=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
