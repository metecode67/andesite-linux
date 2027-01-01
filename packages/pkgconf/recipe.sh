name=pkgconf
version=3.0.11
release=2
summary="Compiler and linker flags for development libraries (pkg-config)"
url="http://pkgconf.org/"
license="ISC"
sources=("https://distfiles.ariadne.space/pkgconf/pkgconf-$version.tar.xz")
sha256=("d0cd841bc8e55b9da888106c00dc256d05b7d1d8e5a46f4be4eb4c5125bd2dc4")
depends=(musl)
provides=("pkg-config=$version")

build() {
	./configure --prefix=/usr --sysconfdir=/etc --libdir=/usr/lib --disable-static \
		--with-pkg-config-dir=/usr/lib/pkgconfig:/usr/share/pkgconfig \
		--with-system-libdir=/usr/lib:/lib --with-system-includedir=/usr/include
	make
}
package() {
	make DESTDIR="$PKG" install
	ln -s pkgconf "$PKG/usr/bin/pkg-config"
	ln -s pkgconf.1 "$PKG/usr/share/man/man1/pkg-config.1"
	ln -s pkgconf "$PKG/usr/bin/$TARGET-pkg-config"
}
