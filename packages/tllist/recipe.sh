name=tllist
version=1.1.0
release=1
summary="Typed linked list C header"
url="https://codeberg.org/dnkl/tllist"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/v3.24/tllist-$version.tar.gz")
sha256=("0e7b7094a02550dd80b7243bcffc3671550b0f1d8ba625e4dff52517827d5d23")
depends=()
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
