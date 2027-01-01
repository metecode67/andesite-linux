name=labwc
version=0.20.4
release=4
summary="Stacking Wayland compositor"
url="https://labwc.github.io/"
license="GPL-2.0-only"
sources=("labwc-$version.tar.gz::https://github.com/labwc/labwc/archive/refs/tags/$version.tar.gz")
sha256=("5147d06c53fb685828b8f5893af5909096544687170c9c380a3f8a26597c41d0")
depends=(wlroots wayland libxkbcommon libxml2 glib cairo pango libinput pixman libpng libdrm libsfdo libxcb xcb-util-wm)
makedepends=(meson wayland-protocols scdoc gettext xorgproto)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dman-pages=enabled -Dxwayland=enabled -Dsvg=disabled -Dicon=enabled -Dlabnag=disabled -Dnls=enabled -Dsystemd-session=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
