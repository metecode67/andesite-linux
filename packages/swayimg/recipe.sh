name=swayimg
version=5.7
release=2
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
	# Upstream's static entry advertises optional loaders not built here. Keep the associations for
	# built-in BMP/PNM/TGA and the JPEG, PNG and WebP loaders enabled above.
	local types="image/bmp;image/x-bmp;image/jpeg;image/jpg;image/pjpeg;image/png;image/x-png;image/webp;"
	types+="image/pbm;image/x-portable-anymap;image/x-portable-bitmap;image/x-portable-graymap;image/x-portable-pixmap;"
	types+="image/x-targa;image/x-tga;"
	sed -i "s|^MimeType=.*|MimeType=$types|" "$PKG/usr/share/applications/swayimg.desktop"
}
