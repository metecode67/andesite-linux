name=swayimg
version=5.7
release=1
summary="Image viewer for Wayland"
url="https://github.com/artemsen/swayimg"
license="MIT"
sources=("swayimg-$version.tar.gz::https://github.com/artemsen/swayimg/archive/refs/tags/v$version.tar.gz")
sha256=("22e602cba022972ccc6e9701827135282679a5a8efc818132fdf56ce40a7d6fa")
depends=(wayland libxkbcommon fontconfig freetype lua libpng libjpeg-turbo libwebp gcc-libs)
makedepends=(meson wayland-protocols)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dversion=$version -Dauto_features=disabled -Dliblua=lua5.4 -Dwayland=enabled -Dcompositor=enabled -Djpeg=enabled -Dpng=enabled -Dwebp=enabled -Dbash=disabled -Ddoc=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	sed -i '/^Type=/a NotShowIn=Andesite;' "$PKG/usr/share/applications/swayimg.desktop"
}
