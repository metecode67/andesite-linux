name=cmake
version=4.5.2
release=1
summary="Cross-platform build system generator"
url="https://cmake.org/"
license="BSD-3-Clause"
sources=("https://cmake.org/files/v${version%.*}/cmake-$version.tar.gz")
sha256=("643d30d1e939eaf827a9a8c4f1ec3ff67c2f6df9f8b90dc523f2c37eb545a2a7")
depends=(gcc-libs curl expat zlib bzip2 xz zstd)

build() {
	# jsoncpp, libuv, librhash, cppdap and libarchive are used by cmake alone,
	# so its bundled copies are linked in statically.
	./bootstrap --prefix=/usr --mandir=/share/man --docdir=/share/doc/cmake \
		--parallel="$JOBS" --generator="Unix Makefiles" \
		--system-curl --system-expat --system-zlib --system-bzip2 --system-liblzma --system-zstd \
		--no-qt-gui -- -DCMAKE_BUILD_TYPE=None -DBUILD_TESTING=OFF
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
	cd "$PKG/usr/share"
	rm -rf ./doc ./emacs ./vim ./cmake-*/Help
}
