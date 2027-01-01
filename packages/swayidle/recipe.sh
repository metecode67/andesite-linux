name=swayidle
version=1.9.1
release=2
summary="Idle management daemon for Wayland"
url="https://github.com/swaywm/swayidle"
license="MIT"
sources=("swayidle-$version.tar.gz::https://github.com/swaywm/swayidle/archive/refs/tags/v$version.tar.gz")
sha256=("846372a151e9f65bbc50e86d600fc7d7f9e494c3e2fcbc23b4d1ead9a13bcd1e")
depends=(wayland bash)
makedepends=(meson wayland-protocols scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dlogind=disabled -Dman-pages=enabled -Dzsh-completions=false -Dfish-completions=false -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
