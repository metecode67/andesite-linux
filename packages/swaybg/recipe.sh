name=swaybg
version=1.2.2
release=1
summary="Wallpaper tool for Wayland"
url="https://github.com/swaywm/swaybg"
license="MIT"
sources=("swaybg-$version.tar.gz::https://github.com/swaywm/swaybg/archive/refs/tags/v$version.tar.gz")
sha256=("94e5c06a765d969e554b0f321f9cdf9c283a3fdaf70ad4e3d28163b21bd4d240")
depends=(wayland cairo)
makedepends=(meson wayland-protocols scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dgdk-pixbuf=disabled -Dman-pages=enabled -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
