name=libjpeg-turbo
version=3.2.2
release=1
summary="SIMD-accelerated JPEG codec"
url="https://libjpeg-turbo.org/"
license="IJG AND BSD-3-Clause AND Zlib"
sources=("libjpeg-turbo-$version.tar.gz::https://github.com/libjpeg-turbo/libjpeg-turbo/archive/refs/tags/$version.tar.gz")
sha256=("4472c52069c5e42ceb073ecf56cfb88c832227c7e04a6d2b53fe32cd47c7e4d9")
depends=(musl)
makedepends=(cmake ninja nasm)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr \
		-DCMAKE_INSTALL_LIBDIR=lib -DENABLE_STATIC=OFF -DWITH_JPEG8=ON -DREQUIRE_SIMD=ON
	ninja -C build -j"$JOBS"
}

check() { ctest --test-dir build; }

package() {
	DESTDIR="$PKG" ninja -C build install
	cd "$PKG/usr/share" && rm -rf ./doc
}
