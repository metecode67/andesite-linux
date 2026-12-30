name=glslang
version=1.4.370.0
release=1
summary="GLSL and HLSL compiler, to SPIR-V"
url="https://github.com/KhronosGroup/glslang"
license="BSD-3-Clause AND Apache-2.0 AND MIT"
sources=("glslang-$version.tar.gz::https://github.com/KhronosGroup/glslang/archive/refs/tags/vulkan-sdk-$version.tar.gz")
sha256=("c0e4fff6c3399ef024b01c26153763e31ac82306709c5fb02da43f37407d1e4c")
depends=(spirv-tools gcc-libs)
makedepends=(cmake ninja python spirv-headers)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_SKIP_RPATH=ON \
		-DBUILD_SHARED_LIBS=ON -DBUILD_EXTERNAL=OFF -DALLOW_EXTERNAL_SPIRV_TOOLS=ON -DGLSLANG_TESTS=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
