name=harfbuzz-icu
version=15.2.0
release=1
summary="ICU integration of the text shaping engine HarfBuzz"
url="https://harfbuzz.github.io/"
license="MIT"
# The same source as harfbuzz. Built apart, so that the desktop does not depend on ICU's 30 MB.
sources=("harfbuzz-$version.tar.gz::https://github.com/harfbuzz/harfbuzz/archive/refs/tags/$version.tar.gz")
sha256=("4e0a74d85b38a5ade5e4556e00d07fbfb9fa6b0ef24816949d46518fea89e2df")
depends=(harfbuzz icu)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload \
		-Dicu=enabled -Dglib=disabled -Dgobject=disabled -Dfreetype=enabled -Dcairo=disabled -Dintrospection=disabled \
		-Dtests=disabled -Ddocs=disabled -Dbenchmark=disabled -Dutilities=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$SRC/all" meson install -C build --no-rebuild
	install -dm755 "$PKG/usr/lib/pkgconfig"
	cp -a "$SRC"/all/usr/lib/libharfbuzz-icu.so* "$PKG/usr/lib/"
	install -Dm644 "$SRC/all/usr/include/harfbuzz/hb-icu.h" "$PKG/usr/include/harfbuzz/hb-icu.h"
	install -Dm644 "$SRC/all/usr/lib/pkgconfig/harfbuzz-icu.pc" "$PKG/usr/lib/pkgconfig/harfbuzz-icu.pc"
}
