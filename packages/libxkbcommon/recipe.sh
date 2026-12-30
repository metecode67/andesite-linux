name=libxkbcommon
version=1.13.3
release=1
summary="Keymap handling library"
url="https://xkbcommon.org/"
license="MIT"
sources=("libxkbcommon-$version.tar.gz::https://github.com/xkbcommon/libxkbcommon/archive/refs/tags/xkbcommon-$version.tar.gz")
sha256=("b50339154ec5351fe985cfa874cd3367e1e656b2688a1f23f3ed856fbb94d6f2")
depends=(xkeyboard-config musl x11-locale)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Denable-x11=false -Denable-xkbregistry=false -Denable-docs=false -Denable-tools=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
