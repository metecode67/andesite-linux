name=fltk
version=1.4.5
release=2
summary="Small C++ toolkit, Wayland backend"
url="https://www.fltk.org/"
license="LGPL-2.0-only WITH FLTK-exception"
sources=("fltk-$version.tar.gz::https://github.com/fltk/fltk/archive/refs/tags/release-$version.tar.gz")
sha256=("7715e69ce081fa9ce6da48bb0dd3b07a4cf2cf937813814c04272f36fff593ea")
depends=(gcc-libs wayland libxkbcommon cairo pango dbus libpng libjpeg-turbo zlib bash coreutils)
makedepends=(cmake ninja wayland-protocols)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
		-DFLTK_BACKEND_WAYLAND=ON -DFLTK_BACKEND_X11=OFF -DFLTK_BUILD_GL=OFF -DFLTK_BUILD_SHARED_LIBS=ON \
		-DFLTK_BUILD_FLUID=OFF -DFLTK_BUILD_FLTK_OPTIONS=OFF -DFLTK_BUILD_TEST=OFF -DFLTK_BUILD_HTML_DOCS=OFF \
		-DFLTK_BUILD_PDF_DOCS=OFF -DFLTK_USE_SYSTEM_LIBDECOR=OFF -DFLTK_USE_LIBDECOR_GTK=OFF \
		-DFLTK_USE_SYSTEM_LIBPNG=ON -DFLTK_USE_SYSTEM_LIBJPEG=ON -DFLTK_USE_SYSTEM_ZLIB=ON
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
