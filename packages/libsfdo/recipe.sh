name=libsfdo
version=0.1.4
release=1
summary="Library for freedesktop.org base directories, icons and desktop files"
url="https://gitlab.freedesktop.org/vyivel/libsfdo"
license="BSD-2-Clause"
sources=("libsfdo-$version.tar.gz::https://gitlab.freedesktop.org/vyivel/libsfdo/-/archive/v$version/libsfdo-v$version.tar.gz")
sha256=("9d74a9bff1f872e38ab662d8e2b5f6ecd404d7f82f84e9c324013f856688fa2d")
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
