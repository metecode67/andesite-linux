name=foot
version=1.29.0
release=1
summary="Fast Wayland terminal emulator"
url="https://codeberg.org/dnkl/foot"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/edge/foot-$version.tar.gz")
sha256=("52020beae63a66e747d8712e07d5dbf36c2133b04b7153dc53e1366f085a4e38")
depends=(wayland libxkbcommon fcft pixman fontconfig utf8proc)
makedepends=(meson wayland-protocols tllist scdoc ncurses)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Ddefault-terminfo=foot -Dterminfo=enabled -Dthemes=true -Dgrapheme-clustering=enabled -Dtests=false -Ddocs=enabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
