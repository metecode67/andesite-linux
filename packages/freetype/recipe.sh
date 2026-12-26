name=freetype
version=2.15.0
release=1
summary="Font rendering library"
url="https://freetype.org/"
license="FTL OR GPL-2.0-only"
sources=("https://downloads.sourceforge.net/freetype/freetype-$version.tar.xz")
sha256=("93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5")
depends=(zlib bzip2 libpng)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dbrotli=disabled -Dharfbuzz=dynamic -Dbzip2=enabled -Dpng=enabled -Dzlib=system
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
