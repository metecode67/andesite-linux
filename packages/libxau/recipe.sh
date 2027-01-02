name=libxau
version=1.0.12
release=2
summary="Library for the X authority file"
url="https://www.x.org/"
license="MIT"
sources=("https://xorg.freedesktop.org/archive/individual/lib/libXau-$version.tar.gz")
sha256=("2402dd938da4d0a332349ab3d3586606175e19cb32cb9fe013c19f1dc922dcee")
depends=(musl)
makedepends=(pkgconf xorgproto)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
}
