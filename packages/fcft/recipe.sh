name=fcft
version=3.3.3
release=1
summary="Font loading and glyph rasterization"
url="https://codeberg.org/dnkl/fcft"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/v3.24/fcft-$version.tar.gz")
sha256=("c0d8d485b45b1af829f73101d6588f404a32bf3c7543236b1a4707d44be81b60")
depends=(freetype fontconfig harfbuzz pixman utf8proc)
makedepends=(meson tllist scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dgrapheme-shaping=enabled -Drun-shaping=enabled -Ddocs=enabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
