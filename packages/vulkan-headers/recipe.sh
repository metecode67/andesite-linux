name=vulkan-headers
version=1.4.372
release=1
summary="Vulkan API headers"
url="https://github.com/KhronosGroup/Vulkan-Headers"
license="Apache-2.0 OR MIT"
sources=("vulkan-headers-$version.tar.gz::https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v$version.tar.gz")
sha256=("836b7b577972bbc7b263a0f42471dae3763f73b1c9936c07995abf53daaaa182")
depends=()

package() {
	mkdir -p "$PKG/usr/include"
	cp -r include/vulkan include/vk_video "$PKG/usr/include/"
}
