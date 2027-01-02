name=vulkan-tools
version=1.4.372
release=2
summary="vulkaninfo, and the cube that shows whether Vulkan works"
url="https://github.com/KhronosGroup/Vulkan-Tools"
license="Apache-2.0"
sources=("vulkan-tools-$version.tar.gz::https://github.com/KhronosGroup/Vulkan-Tools/archive/refs/tags/v$version.tar.gz")
sha256=("fdd5cf60b773937a0cbcfae410b1a5ea5644ee8f0046ff4d453e3624d3e8b54b")
depends=(vulkan-loader wayland gcc-libs)
makedepends=(cmake ninja python vulkan-headers wayland-protocols glslang)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
		-DBUILD_WSI_XCB_SUPPORT=OFF -DBUILD_WSI_XLIB_SUPPORT=OFF -DBUILD_WSI_WAYLAND_SUPPORT=ON -DBUILD_WSI_DIRECTFB_SUPPORT=OFF \
		-DBUILD_ICD=OFF -DBUILD_TESTS=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
