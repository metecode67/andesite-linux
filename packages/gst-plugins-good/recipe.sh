name=gst-plugins-good
version=1.28.10
release=1
summary="GStreamer: containers and filters for web media"
url="https://gstreamer.freedesktop.org/"
license="LGPL-2.1-or-later"
sources=("https://gstreamer.freedesktop.org/src/gst-plugins-good/gst-plugins-good-$version.tar.xz")
sha256=("1d5b4eadb355abebc73007431040802697331f50800b301369dcdbe1435ecd80")
depends=(gst-plugins-base zlib bzip2)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dauto_features=disabled -Dpackage-origin=https://github.com/metecode67/andesite-linux -Dexamples=disabled -Dtests=disabled -Daudioparsers=enabled -Dautodetect=enabled -Ddeinterlace=enabled -Dicydemux=enabled -Did3demux=enabled -Disomp4=enabled -Dmatroska=enabled -Dinterleave=enabled -Dvideofilter=enabled -Dwavparse=enabled -Daudiofx=enabled -Dv4l2=enabled -Dv4l2-libv4l2=disabled -Dv4l2-gudev=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
