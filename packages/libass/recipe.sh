name=libass
version=0.17.5
release=1
summary="Subtitle renderer"
url="https://github.com/libass/libass"
license="ISC"
sources=("https://github.com/libass/libass/releases/download/$version/libass-$version.tar.xz")
sha256=("2dca25c0e0c837ddf00b52011b3f82cac1e4ddd3ad018227806b0c2288864acc")
depends=(freetype fribidi harfbuzz fontconfig)
makedepends=(meson nasm)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dtest=disabled -Dcompare=disabled -Dprofile=disabled -Dcheckasm=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
