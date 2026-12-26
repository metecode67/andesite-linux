name=libdisplay-info
version=0.4.0
release=1
summary="EDID and DisplayID library"
url="https://gitlab.freedesktop.org/emersion/libdisplay-info"
license="MIT"
sources=("https://gitlab.freedesktop.org/emersion/libdisplay-info/-/releases/$version/downloads/libdisplay-info-$version.tar.xz")
sha256=("43b180baa143e2035654759d84e2b2f5ee77d5fe817c423838c7fe59c0d68459")
depends=(musl)
makedepends=(meson hwdata)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
