name=xcb-proto
version=1.17.0
release=1
summary="Descriptions of the X protocol, from which libxcb is made"
url="https://xcb.freedesktop.org/"
license="MIT"
sources=("https://xorg.freedesktop.org/archive/individual/proto/xcb-proto-$version.tar.gz")
sha256=("392d3c9690f8c8202a68fdb89c16fd55159ab8d65000a6da213f4a1576e97a16")
depends=(python)

build() {
	./configure --prefix=/usr
}

package() {
	make DESTDIR="$PKG" install
}
