name=wayland-protocols
version=1.50
release=1
summary="Wayland protocol extensions"
url="https://wayland.freedesktop.org/"
license="MIT"
sources=("https://gitlab.freedesktop.org/wayland/wayland-protocols/-/releases/$version/downloads/wayland-protocols-$version.tar.xz")
sha256=("4460c20cfcf68b994a5ee206ed15fc19ad312f16c96075186e83b0e3f4aa48a5")
depends=()
makedepends=(meson wayland)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dtests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
