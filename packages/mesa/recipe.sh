name=mesa
version=26.3.3
release=1
summary="OpenGL, OpenGL ES and EGL drivers"
url="https://www.mesa3d.org/"
license="MIT"
sources=("https://archive.mesa3d.org/mesa-$version.tar.xz")
sha256=("36d5dd6f96244ceb3ab27e93cd20da63c8c57800151d032955d4d7adc81df025")
depends=(libdrm wayland zlib zstd expat elfutils eudev gcc-libs)
makedepends=(meson python-mako python-pyyaml python-packaging wayland-protocols bison flex)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dplatforms=wayland -Dgallium-drivers=softpipe,virgl,radeonsi,r600,nouveau,svga -Dvulkan-drivers= -Dllvm=disabled -Dglx=disabled -Degl=enabled -Dgbm=enabled -Dgles1=disabled -Dgles2=enabled -Dopengl=true -Dvideo-codecs= -Dgallium-va=disabled -Dglvnd=disabled -Dlibunwind=disabled -Dvalgrind=disabled -Dlmsensors=disabled -Dbuild-tests=false -Dtools=
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
