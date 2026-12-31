name=wl-clipboard
version=2.3.0
release=3
summary="Command-line clipboard for Wayland"
url="https://github.com/bugaevc/wl-clipboard"
license="GPL-3.0-or-later"
sources=("wl-clipboard-$version.tar.gz::https://github.com/bugaevc/wl-clipboard/archive/refs/tags/v$version.tar.gz")
sha256=("b4dc560973f0cd74e02f817ffa2fd44ba645a4f1ea94b7b9614dacc9f895f402")
depends=(wayland file)
makedepends=(meson wayland-protocols)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

check() { sh "$RECIPE/test-mime.sh"; }

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
