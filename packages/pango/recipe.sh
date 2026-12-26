name=pango
version=1.58.3
release=1
summary="Text layout and rendering"
url="https://www.gtk.org/docs/architecture/pango"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/pango/${version%.*}/pango-$version.tar.xz")
sha256=("bab2411e28bfa926997be9846761ca67f6eb333f57d3bd6ef27fc576f9a38aac")
depends=(cairo harfbuzz fribidi fontconfig glib)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=disabled -Dxft=disabled -Dlibthai=disabled -Dsysprof=disabled -Ddocumentation=false -Dman-pages=false -Dbuild-testsuite=false -Dbuild-examples=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
