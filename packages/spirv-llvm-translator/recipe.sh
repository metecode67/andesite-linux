name=spirv-llvm-translator
version=23.1.5
release=2
summary="Translator between LLVM IR and SPIR-V"
url="https://github.com/KhronosGroup/SPIRV-LLVM-Translator"
license="NCSA"
sources=("spirv-llvm-translator-$version.tar.gz::https://github.com/KhronosGroup/SPIRV-LLVM-Translator/archive/refs/tags/v$version.tar.gz")
sha256=("0cc0713460a560a8a3504a54eeb50c2816c8a75e4d267357c4411d52f9f12612")
depends=(llvm-libs spirv-tools gcc-libs)
makedepends=(cmake ninja llvm spirv-headers)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_SKIP_RPATH=ON -DBUILD_SHARED_LIBS=ON \
		-DLLVM_EXTERNAL_SPIRV_HEADERS_SOURCE_DIR=/usr -DLLVM_SPIRV_INCLUDE_TESTS=OFF -DCCACHE_ALLOWED=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
