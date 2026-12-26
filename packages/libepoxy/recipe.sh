name=libepoxy
version=1.5.10
release=1
summary="OpenGL function pointer management"
url="https://github.com/anholt/libepoxy"
license="MIT"
sources=("libepoxy-$version.tar.gz::https://github.com/anholt/libepoxy/archive/refs/tags/$version.tar.gz")
sha256=("a7ced37f4102b745ac86d6a70a9da399cc139ff168ba6b8002b4d8d43c900c15")
depends=(mesa)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dglx=no -Degl=yes -Dx11=false -Dtests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
