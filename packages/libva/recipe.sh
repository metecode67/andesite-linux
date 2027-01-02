name=libva
version=2.24.1
release=2
summary="Library for video decoding on the graphics card (VA-API)"
url="https://github.com/intel/libva"
license="MIT"
sources=("libva-$version.tar.gz::https://github.com/intel/libva/archive/refs/tags/$version.tar.gz")
sha256=("0b4a3649ee8d683b9cce2ef094df4fb039d276c0cef7e49337c43d3b297b9f42")
depends=(libdrm wayland)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dwith_x11=no -Dwith_glx=no -Dwith_wayland=yes -Ddriverdir=/usr/lib/dri
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
