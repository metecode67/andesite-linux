name=brotli
version=1.2.1
release=1
summary="Brotli compression"
url="https://github.com/google/brotli"
license="MIT"
sources=("brotli-$version.tar.gz::https://github.com/google/brotli/archive/refs/tags/v$version.tar.gz")
sha256=("98d35d11a78dc453aebb7d10c3748f3f73ff78c8267c0dc697b8631f67bf7e8f")
depends=(musl)
makedepends=(cmake ninja)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
