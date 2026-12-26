name=basu
version=0.2.1
release=1
summary="sd-bus library extracted from systemd"
url="https://sr.ht/~emersion/basu/"
license="LGPL-2.1-or-later"
sources=("https://distfiles.alpinelinux.org/distfiles/v3.24/basu-$version.tar.gz")
sha256=("43b327073d1ac7bc6cbc0d3dfff729348fc970dfff0551ad40e366332e990204")
depends=(musl)
makedepends=(meson gperf)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dlibcap=disabled -Daudit=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
