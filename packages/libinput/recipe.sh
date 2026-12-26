name=libinput
version=1.33.1
release=1
summary="Input device handling library"
url="https://www.freedesktop.org/wiki/Software/libinput/"
license="MIT"
sources=("https://gitlab.freedesktop.org/libinput/libinput/-/archive/$version/libinput-$version.tar.gz")
sha256=("3e76b6840a74ad2392cf03bfa16ca21209ed555e1c50c7bc193821c9c209053b")
depends=(libevdev mtdev eudev)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dlibwacom=false -Dlua-plugins=disabled -Ddebug-gui=false -Dtests=false -Ddocumentation=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
