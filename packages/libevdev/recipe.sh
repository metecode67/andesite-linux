name=libevdev
version=1.14.0
release=1
summary="Wrapper library for evdev input devices"
url="https://www.freedesktop.org/wiki/Software/libevdev/"
license="MIT"
sources=("https://www.freedesktop.org/software/libevdev/libevdev-$version.tar.xz")
sha256=("5a0966c7110648665983848bad696c7acba614a2160d2865d535397101007332")
depends=(musl)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dtests=disabled -Ddocumentation=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
