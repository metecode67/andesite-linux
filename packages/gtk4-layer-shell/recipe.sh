name=gtk4-layer-shell
version=1.3.0
release=1
summary="Panels and lock screens for GTK 4 on Wayland"
url="https://github.com/wmww/gtk4-layer-shell"
license="MIT"
sources=("gtk4-layer-shell-$version.tar.gz::https://github.com/wmww/gtk4-layer-shell/archive/refs/tags/v$version.tar.gz")
sha256=("1ebb01ab14e98afd1727f68f64981c37bd23305b1f131f5667c02b94cf593192")
depends=(gtk4 wayland)
makedepends=(meson wayland-protocols)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dexamples=false -Ddocs=false -Dtests=false -Dintrospection=false -Dvapi=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
