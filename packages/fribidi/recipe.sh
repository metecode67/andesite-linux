name=fribidi
version=1.0.18
release=1
summary="Unicode bidirectional algorithm"
url="https://github.com/fribidi/fribidi"
license="LGPL-2.1-or-later"
sources=("fribidi-$version.tar.gz::https://github.com/fribidi/fribidi/archive/refs/tags/v$version.tar.gz")
sha256=("01f15887e32a9d84503121e2da031f166ac07ca8e0c350aef2dbbeaad0f75b1d")
depends=(musl)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Ddocs=false -Dtests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
