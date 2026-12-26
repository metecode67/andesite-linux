name=bubblewrap
version=0.13.1
release=1
summary="Unprivileged sandboxing tool"
url="https://github.com/containers/bubblewrap"
license="LGPL-2.0-or-later"
sources=("bubblewrap-$version.tar.gz::https://github.com/containers/bubblewrap/archive/refs/tags/v$version.tar.gz")
sha256=("b5cdc362b4bbe8906318ec68418de1fb050a8c6701534a81c0e94088ad74c22e")
depends=(libcap)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dselinux=disabled -Dman=disabled -Dtests=false -Dbash_completion=disabled -Dzsh_completion=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
