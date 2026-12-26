name=foot
version=1.29.0
release=1
summary="Fast Wayland terminal emulator"
url="https://codeberg.org/dnkl/foot"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/edge/foot-$version.tar.gz")
sha256=("52020beae63a66e747d8712e07d5dbf36c2133b04b7153dc53e1366f085a4e38")
depends=(wayland libxkbcommon fcft pixman fontconfig utf8proc ncurses)
makedepends=(meson wayland-protocols tllist scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Ddefault-terminfo=foot -Dterminfo=disabled -Dthemes=true -Dgrapheme-clustering=enabled -Dtests=false -Ddocs=enabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# The desktop's own configuration is in andesite-desktop.
	mkdir -p "$PKG/usr/share/doc/foot"
	mv "$PKG/etc/xdg/foot/foot.ini" "$PKG/usr/share/doc/foot/foot.ini.example"
	cd "$PKG" && rmdir -p etc/xdg/foot
	# These entries would only clutter the launcher.
	rm "$PKG/usr/share/applications/foot-server.desktop" "$PKG/usr/share/applications/footclient.desktop"
	# The Andesite desktop has its own Terminal entry.
	sed -i '/^Type=/a NotShowIn=Andesite;' "$PKG/usr/share/applications/foot.desktop"
}
