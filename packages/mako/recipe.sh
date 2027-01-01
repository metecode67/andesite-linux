name=mako
version=1.11.0
release=2
summary="Notification daemon for Wayland"
url="https://github.com/emersion/mako"
license="MIT"
sources=("mako-$version.tar.gz::https://github.com/emersion/mako/archive/refs/tags/v$version.tar.gz")
sha256=("72d11d3fca20a3dfbca0107ff875eace479751be0cf2ddd1dd5bafa131ac7282")
depends=(wayland cairo pango basu dbus bash)
makedepends=(meson wayland-protocols scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dsd-bus-provider=basu -Dicons=disabled -Dman-pages=enabled -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
