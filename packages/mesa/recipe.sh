name=mesa
version=26.3.3
release=2
summary="OpenGL, OpenGL ES and EGL, with the drivers for all graphics cards"
url="https://www.mesa3d.org/"
license="MIT"
sources=("https://archive.mesa3d.org/mesa-$version.tar.xz")
sha256=("36d5dd6f96244ceb3ab27e93cd20da63c8c57800151d032955d4d7adc81df025")
depends=(libdrm wayland zlib zstd expat elfutils eudev gcc-libs llvm-libs)
makedepends=(meson python-mako python-pyyaml python-packaging wayland-protocols bison flex libva
	llvm clang spirv-llvm-translator spirv-tools glslang vulkan-headers venus-protocol)
subpackages=(mesa-vulkan)
summary_mesa_vulkan="Vulkan drivers for Intel, AMD and virtual graphics cards, and one for the processor"
depends_mesa_vulkan=(mesa)

build() {
	# OpenGL ES 1 is on, because programs that do not say what they want (GTK) are only offered configurations that support it.
	# Left out: nvk (Vulkan for NVIDIA) and rusticl (OpenCL), which are written in Rust.
	# LLVM compiles shaders for the processor (llvmpipe, lavapipe). The AMD drivers use their own compiler, ACO.
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Db_ndebug=true -Dplatforms=wayland -Dglx=disabled -Degl=enabled -Dgbm=enabled -Dgles1=enabled -Dgles2=enabled -Dopengl=true \
		-Dgallium-drivers=llvmpipe,iris,crocus,i915,radeonsi,r600,r300,nouveau,virgl,svga \
		-Dvulkan-drivers=intel,intel_hasvk,amd,swrast,virtio -Dvulkan-layers=device-select \
		-Dllvm=enabled -Dshared-llvm=enabled -Damd-use-llvm=false -Dgallium-rusticl=false \
		-Dgallium-va=enabled -Dvideo-codecs=all -Dglvnd=disabled -Dlibunwind=disabled -Dvalgrind=disabled -Dlmsensors=disabled \
		-Dbuild-tests=false -Dtools=
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}

package_mesa_vulkan() {
	mkdir -p "$SUBPKG"/usr/{lib,share}
	mv "$PKG"/usr/lib/libvulkan_* "$PKG"/usr/lib/libVkLayer_* "$SUBPKG/usr/lib/"
	mv "$PKG/usr/share/vulkan" "$SUBPKG/usr/share/"
}
