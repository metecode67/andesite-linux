name=vulkan-loader
version=1.4.370.0
release=1
summary="Vulkan library: loads the driver of the graphics card"
url="https://github.com/KhronosGroup/Vulkan-Loader"
license="Apache-2.0"
sources=("vulkan-loader-$version.tar.gz::https://github.com/KhronosGroup/Vulkan-Loader/archive/refs/tags/vulkan-sdk-$version.tar.gz")
sha256=("9cee8f35624609197e5d9893867bd49b6be2c527099925bf782c916883abaff3")
# A program that uses Vulkan needs the loader, and the loader is of no use without drivers.
depends=(mesa-vulkan)
makedepends=(cmake ninja python vulkan-headers wayland)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_SYSCONFDIR=/etc \
		-DBUILD_WSI_XCB_SUPPORT=OFF -DBUILD_WSI_XLIB_SUPPORT=OFF -DBUILD_WSI_WAYLAND_SUPPORT=ON -DBUILD_TESTS=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
