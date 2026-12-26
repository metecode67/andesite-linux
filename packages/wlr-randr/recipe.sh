name=wlr-randr
version=0.5.0
release=1
summary="Display settings from the command line"
url="https://gitlab.freedesktop.org/emersion/wlr-randr"
license="MIT"
sources=("https://gitlab.freedesktop.org/emersion/wlr-randr/-/releases/v$version/downloads/wlr-randr-$version.tar.gz")
sha256=("a64b6eb296d1c75af098fa2d229f9aaf3ceae45eeff24056930bd4bc613c6a5e")
depends=(wayland)
makedepends=(meson scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
