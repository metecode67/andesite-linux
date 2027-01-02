name=seatd
version=0.9.3
release=2
summary="Seat management daemon and library"
url="https://sr.ht/~kennylevinsen/seatd/"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/v3.24/seatd-$version.tar.gz")
sha256=("302564d54d8e28191fadfd734f2675ecb0c9e0615a58011b89ef15dfa4dbaa96")
depends=(musl andesite-init)
makedepends=(meson scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dlibseat-logind=disabled -Dlibseat-seatd=enabled -Dlibseat-builtin=enabled -Dserver=enabled -Dman-pages=enabled -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/seatd.service" "$PKG/usr/lib/dinit.d/seatd"
}
