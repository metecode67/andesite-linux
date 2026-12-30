name=webp-pixbuf-loader
version=0.2.7
release=1
summary="WebP pictures in programs that use GdkPixbuf"
url="https://github.com/aruiz/webp-pixbuf-loader"
license="LGPL-2.0-or-later"
sources=("webp-pixbuf-loader-$version.tar.gz::https://github.com/aruiz/webp-pixbuf-loader/archive/refs/tags/$version.tar.gz")
sha256=("61ce5e8e036043f9d0e78c1596a621788e879c52aedf72ab5e78a8c44849411a")
depends=(glib gdk-pixbuf libwebp)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Dupdate_cache=false
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
