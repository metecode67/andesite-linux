name=fuzzel
version=1.15.1
release=2
summary="Application launcher for Wayland"
url="https://codeberg.org/dnkl/fuzzel"
license="MIT"
sources=("fuzzel-$version.tar.gz::https://codeberg.org/dnkl/fuzzel/archive/$version.tar.gz")
sha256=("c3ac956fc8dc1056d3db3a670efa2bbd9cb6be229f43fa3ca64d52f7445072af")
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
