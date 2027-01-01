name=libinput
version=1.33.1
release=2
summary="Input device handling library"
url="https://www.freedesktop.org/wiki/Software/libinput/"
license="MIT"
sources=("https://gitlab.freedesktop.org/libinput/libinput/-/archive/$version/libinput-$version.tar.gz")
sha256=("content:ace3d06a47cdbe4b8b6f7a2747050e809a9ea38d2c92ef59dc23d28c7639ed20")
depends=(libevdev mtdev eudev coreutils python)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dlibwacom=false -Dlua-plugins=disabled -Ddebug-gui=false -Dtests=false -Ddocumentation=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
