name=woff2
version=1.0.3
release=2
summary="Web font compression"
url="https://github.com/google/woff2"
license="MIT"
sources=("woff2-$version.tar.gz::https://github.com/google/woff2/archive/refs/tags/v$version.tar.gz")
sha256=("d57762026a77a83f85f6fac7b73fbf431e3258305cdfd8497447bad5b36f36c3")
depends=(brotli gcc-libs)
makedepends=(cmake ninja)

prepare() { patch -Np1 -i "$RECIPE/convert-output-path.patch"; }

build() {
	# The sources rely on headers that no longer include <cstdint>.
	CXXFLAGS+=" -include cstdint" cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=ON -DCMAKE_SKIP_RPATH=ON
	ninja -C build -j"$JOBS"
}

check() {
	PATH="$PWD/build:$PATH" LD_LIBRARY_PATH="$PWD/build${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
		sh "$RECIPE/test-output-path.sh"
}

package() {
	DESTDIR="$PKG" ninja -C build install
	# Upstream installs the tools only from a static build.
	install -Dm755 -t "$PKG/usr/bin" build/woff2_{compress,decompress,info}
}
