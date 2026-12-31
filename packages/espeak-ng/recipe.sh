name=espeak-ng
version=1.52.0
release=1
summary="Speech synthesizer for more than a hundred languages"
url="https://github.com/espeak-ng/espeak-ng"
license="GPL-3.0-or-later"
sources=("espeak-ng-$version.tar.gz::https://github.com/espeak-ng/espeak-ng/archive/refs/tags/$version.tar.gz")
sha256=("bb4338102ff3b49a81423da8a1a158b420124b055b60fa76cfb4b18677130a23")
depends=(musl sonic)
makedepends=(cmake ninja)

build() {
	# It only makes the sound here; Speech Dispatcher plays it.
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib 		-DBUILD_SHARED_LIBS=ON -DUSE_LIBSONIC=ON -DUSE_LIBPCAUDIO=OFF -DUSE_MBROLA=OFF
	ninja -C build
}

check() { ESPEAK_DATA_PATH=$PWD/build LD_LIBRARY_PATH=$PWD/build/src/libespeak-ng build/src/espeak-ng -q -x --ipa hello | grep h; }

package() {
	DESTDIR="$PKG" ninja -C build install
	rm -rf "$PKG/usr/share/vim"
}
