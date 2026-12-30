name=libsfdo
version=0.1.4
release=1
summary="Library for freedesktop.org base directories, icons and desktop files"
url="https://gitlab.freedesktop.org/vyivel/libsfdo"
license="BSD-2-Clause"
sources=("libsfdo-$version.tar.gz::https://gitlab.freedesktop.org/vyivel/libsfdo/-/archive/v$version/libsfdo-v$version.tar.gz")
sha256=("content:b0fc693219634a68cd6426b2ac4832fccf588547469fcc18e38c864f1471a87b")
depends=(musl)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dexamples=false -Dtests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
