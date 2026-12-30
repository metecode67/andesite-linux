name=gst-plugins-bad
version=1.28.10
release=2
summary="GStreamer: parsers that web video needs"
url="https://gstreamer.freedesktop.org/"
license="LGPL-2.1-or-later"
sources=("https://gstreamer.freedesktop.org/src/gst-plugins-bad/gst-plugins-bad-$version.tar.xz")
sha256=("d1f977b31a955f2e4056bf76e4140aedb6514dd4ac6cf827677053b6778b37ae")
depends=(gst-plugins-base opus libva libdrm)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dauto_features=disabled -Dpackage-origin=https://github.com/metecode67/andesite-linux -Dexamples=disabled -Dtests=disabled -Dintrospection=disabled -Dvideoparsers=enabled -Dcodecalpha=enabled -Dmpegtsdemux=enabled -Dautoconvert=enabled -Dopus=enabled -Dsubenc=enabled -Dva=enabled -Dudev=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
