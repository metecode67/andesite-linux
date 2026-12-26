name=webkitgtk
version=2.54.6
release=1
summary="Web engine for GTK 4 programs"
url="https://webkitgtk.org/"
license="LGPL-2.1-or-later AND BSD-2-Clause"
sources=("https://webkitgtk.org/releases/webkitgtk-$version.tar.xz")
sha256=("805aa90870a94c22832cf2630acb92af3e9ef7fc8992bc70134c443483d1ca1b")
depends=(gtk4 libsoup glib-networking icu harfbuzz-icu libgcrypt libtasn1 libxml2 libxslt sqlite libjpeg-turbo libpng libwebp
	libavif lcms2 woff2 libepoxy mesa libdrm wayland fontconfig freetype cairo eudev gcc-libs
	gst-plugins-base gst-plugins-good gst-plugins-bad gst-libav bubblewrap xdg-dbus-proxy libseccomp)
makedepends=(cmake ninja python perl ruby gperf wayland-protocols gettext)

build() {
	# About 15 GB of memory with four jobs: no debug information, and a frugal linker.
	CFLAGS+=" -g0" CXXFLAGS+=" -g0"
	export CFLAGS CXXFLAGS
	# musl gives threads small stacks; JavaScriptCore and Skia expect more.
	export LDFLAGS="$LDFLAGS -Wl,--no-keep-memory -Wl,-z,stack-size=2097152"
	cmake -G Ninja -B build -DPORT=GTK -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="-DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="-DNDEBUG" \
		-DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_LIBEXECDIR=lib -DCMAKE_SKIP_RPATH=ON \
		-DENABLE_UNIFIED_BUILDS=ON -DUSE_GTK4=ON -DENABLE_X11_TARGET=OFF -DENABLE_WAYLAND_TARGET=ON \
		-DENABLE_DOCUMENTATION=OFF -DENABLE_INTROSPECTION=OFF -DENABLE_JOURNALD_LOG=OFF -DENABLE_MINIBROWSER=OFF \
		-DENABLE_WEBDRIVER=OFF -DENABLE_SPEECH_SYNTHESIS=OFF -DENABLE_SPELLCHECK=OFF -DENABLE_GAMEPAD=OFF \
		-DENABLE_BUBBLEWRAP_SANDBOX=ON -DBWRAP_EXECUTABLE=/usr/bin/bwrap -DDBUS_PROXY_EXECUTABLE=/usr/bin/xdg-dbus-proxy \
		-DUSE_LIBSECRET=OFF -DUSE_LIBHYPHEN=OFF -DUSE_LIBBACKTRACE=OFF -DUSE_JPEGXL=OFF -DUSE_FLITE=OFF \
		-DUSE_AVIF=ON -DUSE_LCMS=ON -DUSE_WOFF2=ON -DUSE_SYSTEM_SYSPROF_CAPTURE=OFF -DUSE_SYSPROF_CAPTURE=OFF -DUSE_SYSTEM_UNIFDEF=OFF
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" ninja -C build install; }
