name=cairo
version=1.18.6
release=2
summary="2D vector graphics library"
url="https://www.cairographics.org/"
license="LGPL-2.1-only OR MPL-1.1"
sources=("https://www.cairographics.org/releases/cairo-$version.tar.xz")
sha256=("1c767308174337a74694da0f3ec069c271452163a1ef4540964c50c301f157d4")
depends=(pixman libpng freetype fontconfig glib zlib bash coreutils)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dxlib=disabled -Dxcb=disabled -Dtests=disabled -Dspectre=disabled -Dsymbol-lookup=disabled -Dglib=enabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
