name=sway
version=1.12
release=2
summary="Tiling Wayland compositor"
url="https://swaywm.org/"
license="MIT"
sources=("sway-$version.tar.gz::https://github.com/swaywm/sway/archive/refs/tags/$version.tar.gz")
sha256=("29ca7caac960d13e02d8213418d91a5422c7c23102a283ceab944c57c5e1efcf")
depends=(wlroots json-c pcre2 pango cairo libevdev basu bash)
makedepends=(meson wayland-protocols scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dgdk-pixbuf=disabled -Dtray=enabled -Dsd-bus-provider=basu -Dzsh-completions=false -Dfish-completions=false -Dman-pages=enabled -Ddefault-wallpaper=false -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# desktop-tiling has a session entry that sets things up first.
	rm "$PKG/usr/share/wayland-sessions/sway.desktop"
	# The desktop's own configuration is in andesite-desktop.
	mkdir -p "$PKG/usr/share/doc/sway"
	mv "$PKG/etc/sway/config" "$PKG/usr/share/doc/sway/config.example"
	cd "$PKG" && rmdir -p etc/sway
}
