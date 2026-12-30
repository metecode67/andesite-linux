name=labwc
version=0.20.3
release=2
summary="Stacking Wayland compositor"
url="https://labwc.github.io/"
license="GPL-2.0-only"
sources=("labwc-$version.tar.gz::https://github.com/labwc/labwc/archive/refs/tags/$version.tar.gz")
sha256=("1e70a5b74f149c5b47da76063dbdf967c44b2d7b6e94d3fdf65f70fc252f65c9")
depends=(wlroots wayland libxkbcommon libxml2 glib cairo pango libinput pixman libpng libdrm libsfdo)
makedepends=(meson wayland-protocols scdoc gettext)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dman-pages=enabled -Dxwayland=disabled -Dsvg=disabled -Dicon=enabled -Dlabnag=disabled -Dnls=enabled -Dsystemd-session=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
