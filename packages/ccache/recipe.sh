name=ccache
version=4.14.4
release=1
summary="Compiler cache"
url="https://ccache.dev/"
license="GPL-3.0-or-later"
sources=("https://github.com/ccache/ccache/releases/download/v$version/ccache-$version.tar.xz")
sha256=("0f07db5da857f9aec867069799f643c8c44f11318521bfcaeb5633159f57310b")
depends=(musl gcc-libs zstd xxhash)
makedepends=(cmake ninja perl)

build() {
	cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_SYSCONFDIR=/etc \
		-DCMAKE_BUILD_TYPE=None -DENABLE_TESTING=OFF -DREDIS_STORAGE_BACKEND=OFF -DENABLE_DOCUMENTATION=OFF \
		-DDEPS=LOCAL -DHTTP_STORAGE_BACKEND=OFF
	ninja -C build -j"$JOBS"
}
package() { DESTDIR="$PKG" ninja -C build install; }
