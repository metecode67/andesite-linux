name=vulkan-loader
version=1.4.372
release=2
summary="Vulkan library: loads the driver of the graphics card"
url="https://github.com/KhronosGroup/Vulkan-Loader"
license="Apache-2.0"
sources=("vulkan-loader-$version.tar.gz::https://github.com/KhronosGroup/Vulkan-Loader/archive/refs/tags/v$version.tar.gz")
sha256=("0a400b745d61499acf28d91094ecd6123bbc893df5dcee835284d9a9eea17880")
# A program that uses Vulkan needs the loader, and the loader is of no use without drivers.
depends=(mesa-vulkan)
makedepends=(cmake ninja python vulkan-headers wayland)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_SYSCONFDIR=/etc \
		-DBUILD_WSI_XCB_SUPPORT=OFF -DBUILD_WSI_XLIB_SUPPORT=OFF -DBUILD_WSI_WAYLAND_SUPPORT=ON -DBUILD_TESTS=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
