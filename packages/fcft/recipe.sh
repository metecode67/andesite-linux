name=fcft
version=3.4.1
release=1
summary="Font loading and glyph rasterization"
url="https://codeberg.org/dnkl/fcft"
license="MIT"
sources=("https://codeberg.org/dnkl/fcft/releases/download/$version/fcft-$version.tar.gz")
sha256=("710b72975778fdeeb4103eff2413f4487fc68938d370f63f2fd39aa914743203")
depends=(freetype fontconfig harfbuzz pixman utf8proc)
makedepends=(meson tllist scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dgrapheme-shaping=enabled -Drun-shaping=enabled -Ddocs=enabled -Dsvg-backend=nanosvg
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
