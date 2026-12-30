name=libdecor
version=0.2.5
release=1
summary="Window decorations for Wayland programs without a toolkit"
url="https://gitlab.freedesktop.org/libdecor/libdecor"
license="MIT"
sources=("https://gitlab.freedesktop.org/libdecor/libdecor/-/archive/$version/libdecor-$version.tar.gz")
sha256=("1d0e9b3d2711dfc4edc21db3c87752a76cd62079cfad447699acda5d49b23536")
depends=(wayland dbus cairo pango)
makedepends=(meson wayland-protocols)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Ddemo=false -Dgtk=disabled -Ddbus=enabled
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
