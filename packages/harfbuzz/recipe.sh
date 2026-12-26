name=harfbuzz
version=15.2.0
release=1
summary="Text shaping engine"
url="https://harfbuzz.github.io/"
license="MIT"
sources=("harfbuzz-$version.tar.gz::https://github.com/harfbuzz/harfbuzz/archive/refs/tags/$version.tar.gz")
sha256=("4e0a74d85b38a5ade5e4556e00d07fbfb9fa6b0ef24816949d46518fea89e2df")
depends=(freetype glib gcc-libs)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dglib=enabled -Dgobject=disabled -Dfreetype=enabled -Dicu=disabled -Dcairo=disabled -Dintrospection=disabled -Dtests=disabled -Ddocs=disabled -Dbenchmark=disabled -Dutilities=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
