name=libxau
version=1.0.11
release=1
summary="Library for the X authority file"
url="https://www.x.org/"
license="MIT"
sources=("https://xorg.freedesktop.org/archive/individual/lib/libXau-$version.tar.gz")
sha256=("3a321aaceb803577a4776a5efe78836eb095a9e44bbc7a465d29463e1a14f189")
depends=(musl)
makedepends=(pkgconf xorgproto)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
}
