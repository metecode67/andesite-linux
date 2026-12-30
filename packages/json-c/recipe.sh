name=json-c
version=0.19
release=1
summary="JSON library in C"
url="https://github.com/json-c/json-c"
license="MIT"
sources=("json-c-$version.tar.gz::https://github.com/json-c/json-c/archive/refs/tags/json-c-$version-20260627.tar.gz")
sha256=("f17a6d7d265cf840dfd8f0f46a606d98c6b5b26dc7cfe27275d1546a213086c8")
depends=(musl)
makedepends=(cmake ninja)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr \
		-DCMAKE_INSTALL_LIBDIR=lib -DBUILD_STATIC_LIBS=OFF -DBUILD_APPS=OFF -DDISABLE_WERROR=ON
	ninja -C build -j"$JOBS"
}

check() { ctest --test-dir build -E json_parse_cli; } # that is the program left out by BUILD_APPS=OFF

package() { DESTDIR="$PKG" ninja -C build install; }
