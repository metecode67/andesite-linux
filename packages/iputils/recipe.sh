name=iputils
version=20250605
release=2
summary="ping, tracepath, arping and clockdiff"
url="https://github.com/iputils/iputils"
license="BSD-3-Clause AND GPL-2.0-or-later"
sources=("iputils-$version.tar.gz::https://github.com/iputils/iputils/archive/refs/tags/$version.tar.gz" 50-ping.conf)
sha256=("19e680c9eef8c079da4da37040b5f5453763205b4edfb1e2c114de77908927e4")
depends=(musl andesite-init)
makedepends=(meson ninja pkgconf linux-headers)

build() {
	meson setup build --prefix=/usr --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-DUSE_CAP=false -DUSE_IDN=false -DUSE_GETTEXT=false -DBUILD_MANS=false -DBUILD_HTML_MANS=false \
		-DNO_SETCAP_OR_SUID=true -DSKIP_TESTS=true
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" ninja -C build install
	install -Dm 644 "$SRC/50-ping.conf" "$PKG/usr/lib/sysctl.d/50-ping.conf"
}
