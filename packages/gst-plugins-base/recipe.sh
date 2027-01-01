name=gst-plugins-base
version=1.28.10
release=2
summary="GStreamer: basic elements and libraries"
url="https://gstreamer.freedesktop.org/"
license="LGPL-2.1-or-later"
sources=("https://gstreamer.freedesktop.org/src/gst-plugins-base/gst-plugins-base-$version.tar.xz")
sha256=("b8794b37bf24ab961444a32e4584d80718ef46f6172b5894a1cff472703520ab")
depends=(gstreamer alsa-lib libogg libvorbis opus mesa libdrm wayland zlib)
makedepends=(meson wayland-protocols)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dauto_features=disabled -Dpackage-origin=https://github.com/metecode67/andesite-linux -Dexamples=disabled -Dtests=disabled -Dintrospection=disabled -Dapp=enabled -Dadder=enabled -Daudioconvert=enabled -Daudiomixer=enabled -Daudiorate=enabled -Daudioresample=enabled -Daudiotestsrc=enabled -Dcompositor=enabled -Dgio=enabled -Dgio-typefinder=enabled -Dplayback=enabled -Dpbtypes=enabled -Drawparse=enabled -Dsubparse=enabled -Dtcp=disabled -Dtypefind=enabled -Dvideoconvertscale=enabled -Dvideorate=enabled -Dvideotestsrc=enabled -Dvolume=enabled -Dalsa=enabled -Dogg=enabled -Dvorbis=enabled -Dopus=enabled -Dgl=enabled -Ddrm=enabled -Dgl_api=gles2 -Dgl_platform=egl -Dgl_winsys=wayland,egl
	# With auto_features disabled, DRM must be explicitly enabled for EGL
	# DMA-BUF upload; a missing header can otherwise silently omit it.
	if ! grep -Eq '^#define[[:space:]]+GST_GL_HAVE_DMABUF[[:space:]]+1[[:space:]]*$' build/gst-libs/gst/gl/gstglconfig.h; then
		echo "GStreamer EGL DMA-BUF upload was not configured" >&2
		return 1
	fi
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
