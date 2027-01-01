name=xorgproto
version=2025.1
release=1
summary="Headers of the X Window System protocols"
url="https://www.x.org/"
license="MIT"
sources=("https://xorg.freedesktop.org/archive/individual/proto/xorgproto-$version.tar.gz")
sha256=("d6f89f65bafb8c9b735e0515882b8a1511e8e864dde5e9513e191629369f2256")
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload
}

package() {
	DESTDIR="$PKG" meson install -C build
}
