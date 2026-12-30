name=spirv-headers
version=1.4.370.0
release=1
summary="SPIR-V headers and grammar files"
url="https://github.com/KhronosGroup/SPIRV-Headers"
license="MIT"
sources=("spirv-headers-$version.tar.gz::https://github.com/KhronosGroup/SPIRV-Headers/archive/refs/tags/vulkan-sdk-$version.tar.gz")
sha256=("81774784df75dbb93a5eb0561e66e90f656bf412f5ddd232cce7360e13fe0263")
depends=()
makedepends=(cmake ninja)

build() { cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DSPIRV_HEADERS_ENABLE_TESTS=OFF; }

package() { DESTDIR="$PKG" ninja -C build install; }
