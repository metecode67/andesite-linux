name=gst-libav
version=1.28.10
release=2
summary="GStreamer: the codecs of FFmpeg"
url="https://gstreamer.freedesktop.org/"
license="LGPL-2.1-or-later"
sources=("https://gstreamer.freedesktop.org/src/gst-libav/gst-libav-$version.tar.xz")
sha256=("0a1988dff6fee52a238544187c58a843091d054b2c93bcb559cb505153930153")
depends=(gst-plugins-base ffmpeg)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dauto_features=disabled -Dpackage-origin=https://github.com/metecode67/andesite-linux 
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
