name=libarchive
version=3.8.12
release=1
summary="Archive library with bsdtar, bsdcpio and unzip"
url="https://www.libarchive.org/"
license="BSD-2-Clause"
sources=("https://github.com/libarchive/libarchive/releases/download/v$version/libarchive-$version.tar.xz")
sha256=("eee4c0cd98fd69ca77fa1d8aaca8fc5ecbb93551f3f577ab4fa81cee86faa950")
depends=(musl zlib bzip2 xz zstd openssl)
makedepends=(pkgconf linux-headers)
provides=(unzip)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static \
		--without-xml2 --without-expat --without-lz4 --without-cng --without-nettle
	make
}

package() {
	make DESTDIR="$PKG" install
	# bsdunzip has the options of Info-ZIP's unzip, which has had no release since 2009.
	ln -s bsdunzip "$PKG/usr/bin/unzip"
	ln -s bsdunzip.1 "$PKG/usr/share/man/man1/unzip.1"
}
