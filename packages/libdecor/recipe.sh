name=libdecor
version=0.2.5
release=1
summary="Window decorations for Wayland programs without a toolkit"
url="https://gitlab.freedesktop.org/libdecor/libdecor"
license="MIT"
sources=("https://gitlab.freedesktop.org/libdecor/libdecor/-/archive/$version/libdecor-$version.tar.gz")
sha256=("content:c307ea6574ad86aba9413e23c038c66d90aae77d2e420f6380d998954c21feaf")
depends=(wayland dbus cairo pango)
makedepends=(meson wayland-protocols)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Ddemo=false -Dgtk=disabled -Ddbus=enabled
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
