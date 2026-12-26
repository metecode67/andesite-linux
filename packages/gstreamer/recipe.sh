name=gstreamer
version=1.28.10
release=1
summary="Multimedia framework"
url="https://gstreamer.freedesktop.org/"
license="LGPL-2.1-or-later"
sources=("https://gstreamer.freedesktop.org/src/gstreamer/gstreamer-$version.tar.xz")
sha256=("041320e1889a998af84084546dbc4028d977727c4b9e247e67b6716dc0e597f8")
depends=(glib libcap)
makedepends=(meson bison flex)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dauto_features=disabled -Dpackage-origin=https://github.com/metecode67/andesite-linux -Dcheck=disabled -Dexamples=disabled -Dtests=disabled -Dbenchmarks=disabled -Dintrospection=disabled -Dptp-helper=disabled -Dregistry=true -Dtools=enabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
