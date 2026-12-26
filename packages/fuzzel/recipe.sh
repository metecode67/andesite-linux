name=fuzzel
version=1.15.0
release=1
summary="Application launcher for Wayland"
url="https://codeberg.org/dnkl/fuzzel"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/edge/fuzzel-$version.tar.gz")
sha256=("95b6c022fc1f1c7ab586d47c1594417cc311bf41ea8f5f8b5641478da7b5cf3b")
depends=(wayland libxkbcommon fcft pixman cairo libpng)
makedepends=(meson wayland-protocols tllist scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Denable-cairo=enabled -Dpng-backend=libpng -Dsvg-backend=nanosvg
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# The desktop's own configuration is in andesite-desktop.
	mkdir -p "$PKG/usr/share/doc/fuzzel"
	mv "$PKG/etc/xdg/fuzzel/fuzzel.ini" "$PKG/usr/share/doc/fuzzel/fuzzel.ini.example"
	cd "$PKG" && rmdir -p etc/xdg/fuzzel
}
