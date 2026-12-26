name=grim
version=1.5.0
release=1
summary="Screenshot tool for Wayland"
url="https://gitlab.freedesktop.org/emersion/grim"
license="MIT"
sources=("https://gitlab.freedesktop.org/emersion/grim/-/releases/v$version/downloads/grim-$version.tar.gz")
sha256=("99708950205d5bfd2e769519fcb6423a9f545175a29c46c7c1cf7965afc4b8eb")
depends=(wayland pixman libpng libjpeg-turbo)
makedepends=(meson wayland-protocols scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Djpeg=enabled -Dman-pages=enabled -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
