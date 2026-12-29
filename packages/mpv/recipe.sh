name=mpv
version=0.42.0
release=1
summary="Media player"
url="https://mpv.io/"
license="GPL-2.0-or-later"
sources=("mpv-$version.tar.gz::https://github.com/mpv-player/mpv/archive/refs/tags/v$version.tar.gz")
sha256=("bcfebbfa2b65a6d88dc97ea18117831072373e38b5785a2afb874ed4df5070dd")
depends=(mesa ffmpeg libass libplacebo wayland libxkbcommon pipewire alsa-lib libjpeg-turbo zlib)
makedepends=(meson wayland-protocols lua5.2)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dauto_features=disabled -Dlua=lua5.2 -Dwayland=enabled -Degl=enabled -Degl-wayland=enabled -Dpipewire=enabled -Dalsa=enabled -Djpeg=enabled -Dzlib=enabled -Diconv=enabled -Dlibmpv=true -Dbuild-date=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
