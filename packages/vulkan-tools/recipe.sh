name=vulkan-tools
version=1.4.370.0
release=1
summary="vulkaninfo, and the cube that shows whether Vulkan works"
url="https://github.com/KhronosGroup/Vulkan-Tools"
license="Apache-2.0"
sources=("vulkan-tools-$version.tar.gz::https://github.com/KhronosGroup/Vulkan-Tools/archive/refs/tags/vulkan-sdk-$version.tar.gz")
sha256=("1fd217d1a7adc4dd224840bd4c606bd8d8423771ce98f7d6288baba2419fccc7")
depends=(vulkan-loader wayland gcc-libs)
makedepends=(cmake ninja python vulkan-headers wayland-protocols glslang)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
		-DBUILD_WSI_XCB_SUPPORT=OFF -DBUILD_WSI_XLIB_SUPPORT=OFF -DBUILD_WSI_WAYLAND_SUPPORT=ON -DBUILD_WSI_DIRECTFB_SUPPORT=OFF \
		-DBUILD_ICD=OFF -DBUILD_TESTS=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
