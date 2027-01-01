name=andesite-splash
version=$DISTRO_VERSION
release=10
summary="Boot splash that also asks for disk passphrases"
url="https://github.com/metecode67/andesite-linux"
license="MIT AND OFL-1.1"
sources=("tree::src/splash")
depends=(andesite-init)
makedepends=(linux-headers)

build() { make CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"; }

package() {
	make DESTDIR="$PKG" install
	install -Dm 644 "$RECIPE/splash" "$PKG/usr/lib/dinit.d/splash"
}
