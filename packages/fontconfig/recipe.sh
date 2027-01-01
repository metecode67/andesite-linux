name=fontconfig
version=2.18.4
release=2
summary="Font configuration and matching"
url="https://www.freedesktop.org/wiki/Software/fontconfig/"
license="MIT"
sources=("https://gitlab.freedesktop.org/fontconfig/fontconfig/-/archive/$version/fontconfig-$version.tar.gz")
sha256=("content:872677825132d030e99e8e2e8aaae22dcf3aac3a67e76f446b6cf0d272fdf218")
# The desktop already has Inter. Headless renderers need one proportional face too.
depends=(freetype expat font-inter)
conffiles=(/etc/fonts/fonts.conf /etc/fonts/conf.d/README)
makedepends=(meson gperf)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Ddoc=disabled -Dtests=disabled -Dnls=disabled -Dcache-build=disabled -Dxml-backend=expat -Ddefault-hinting=slight -Ddefault-sub-pixel-rendering=none
	ninja -C build -j"$JOBS"
}

check() {
	sh "$RECIPE/test-fallback-font.sh" "$PWD/build/fc-match/fc-match" /usr/share/fonts/inter
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/font-cache.trigger" "$PKG/usr/lib/quarry/triggers/font-cache"
}
