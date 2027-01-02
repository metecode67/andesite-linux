name=libsndfile
version=1.2.2
release=2
summary="Reads and writes sound files"
url="https://libsndfile.github.io/libsndfile/"
license="LGPL-2.1-or-later"
sources=("libsndfile-$version.tar.gz::https://github.com/libsndfile/libsndfile/archive/refs/tags/$version.tar.gz")
sha256=("ffe12ef8add3eaca876f04087734e6e8e029350082f3251f565fa9da55b52121")
depends=(musl)
makedepends=(cmake ninja python)

build() {
	# Without FLAC, Ogg and MP3: its one user plays WAV files.
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
		-DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=ON -DENABLE_EXTERNAL_LIBS=OFF -DENABLE_MPEG=OFF \
		-DBUILD_PROGRAMS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF -DINSTALL_MANPAGES=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
