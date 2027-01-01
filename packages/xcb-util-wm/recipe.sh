name=xcb-util-wm
version=0.4.2
release=1
summary="What window managers agree on with X11 programs"
url="https://xcb.freedesktop.org/"
license="MIT"
sources=("https://xorg.freedesktop.org/archive/individual/lib/xcb-util-wm-$version.tar.xz")
sha256=("62c34e21d06264687faea7edbf63632c9f04d55e72114aa4a57bb95e4f888a0b")
depends=(libxcb)
makedepends=(pkgconf xorgproto)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
}
