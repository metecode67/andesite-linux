name=intel-gmmlib
version=22.10.2
release=1
summary="Intel graphics memory management library for media acceleration"
url="https://github.com/intel/gmmlib"
license="MIT"
sources=("gmmlib-$version.tar.gz::https://github.com/intel/gmmlib/archive/refs/tags/intel-gmmlib-$version.tar.gz")
sha256=("94d0038ef92bb65b86d08f004197c56f8d81f82f9ac7a25c202a88afd653a30b")
depends=(gcc-libs)
makedepends=(cmake ninja)

build() {
	cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
		-DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DRUN_TEST_SUITE=OFF
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" cmake --install build
	install -Dm644 LICENSE.md "$PKG/usr/share/licenses/$name/LICENSE.md"
}
