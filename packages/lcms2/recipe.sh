name=lcms2
version=2.20
release=1
summary="Colour management library"
url="https://www.littlecms.com/"
license="MIT"
sources=("lcms2-$version.tar.gz::https://github.com/mm2/Little-CMS/archive/refs/tags/lcms$version.tar.gz")
sha256=("49908a4492fe7fc886517d636474bd953ebe698d38ecd3ee5862dfa308dd43ae")
depends=(musl)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dutils=false -Dtests=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
