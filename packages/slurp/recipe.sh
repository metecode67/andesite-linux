name=slurp
version=1.5.0
release=1
summary="Region selector for Wayland"
url="https://github.com/emersion/slurp"
license="MIT"
sources=("slurp-$version.tar.gz::https://github.com/emersion/slurp/archive/refs/tags/v$version.tar.gz")
sha256=("0fa880d4a93e1c795e3b5929fbea47546df0955bea34fc2f7ffeb1751678f663")
depends=(wayland cairo libxkbcommon)
makedepends=(meson wayland-protocols scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dman-pages=enabled -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
