name=xorgproto
version=2026.2
release=2
summary="Headers of the X Window System protocols"
url="https://www.x.org/"
license="MIT"
sources=("https://xorg.freedesktop.org/archive/individual/proto/xorgproto-$version.tar.gz")
sha256=("0e015dd622e1e06fc6dade914623a4ab3438e2010d7462ac9b920b0b07de1ac1")
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload
}

package() {
	DESTDIR="$PKG" meson install -C build
}
