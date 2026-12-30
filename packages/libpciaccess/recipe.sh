name=libpciaccess
version=0.19
release=1
summary="Library to find and read PCI devices"
url="https://gitlab.freedesktop.org/xorg/lib/libpciaccess"
license="MIT"
sources=("https://www.x.org/releases/individual/lib/libpciaccess-$version.tar.xz")
sha256=("3c55aa86c82e54a4e3109786f0463530d53b36b6d1cfd14616454f985dd2aa43")
depends=(zlib)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Dzlib=enabled -Dpci-ids=/usr/share/hwdata
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
