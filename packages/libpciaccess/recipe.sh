name=libpciaccess
version=0.19.1
release=2
summary="Library to find and read PCI devices"
url="https://gitlab.freedesktop.org/xorg/lib/libpciaccess"
license="MIT"
sources=("https://www.x.org/releases/individual/lib/libpciaccess-$version.tar.xz")
sha256=("4fe577ca49bc019a6a7d2250ce17c1b9be50d8e3035959dd51f8c2cf900ebe49")
depends=(zlib hwdata)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Dzlib=enabled -Dpci-ids=/usr/share/hwdata
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
