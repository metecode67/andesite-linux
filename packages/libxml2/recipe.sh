name=libxml2
version=2.15.4
release=3
summary="XML parser and toolkit"
url="https://gitlab.gnome.org/GNOME/libxml2"
license="MIT"
sources=("https://download.gnome.org/sources/libxml2/${version%.*}/libxml2-$version.tar.xz")
sha256=("98087fd181d9070724f3fbc65c7377db03038eb92bd882374daff44940138821")
depends=(zlib bash coreutils pkgconf)
makedepends=(meson)

build() {
	sed -i "s/'git', 'describe'/'false'/" meson.build
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dpython=disabled -Dicu=disabled -Dhttp=disabled -Dzlib=enabled -Dreadline=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
