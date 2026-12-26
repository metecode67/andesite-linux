name=wayland
version=1.26.0
release=1
summary="Display server protocol libraries"
url="https://wayland.freedesktop.org/"
license="MIT"
sources=("https://gitlab.freedesktop.org/wayland/wayland/-/releases/$version/downloads/wayland-$version.tar.xz")
sha256=("64176eaa46e4969903e286f8e5ef8331affc17fdf03ac9b58381d2b23162b7a3")
depends=(libffi expat)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Ddocumentation=false -Ddtd_validation=false -Dtests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
