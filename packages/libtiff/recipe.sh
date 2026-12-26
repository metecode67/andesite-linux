name=libtiff
version=4.7.2
release=1
summary="TIFF image library"
url="https://libtiff.gitlab.io/libtiff/"
license="libtiff"
sources=("https://download.osgeo.org/libtiff/tiff-$version.tar.xz")
sha256=("4996f0c4f93094719b1ca5c6279b20e588773ba8a247533e486416fb662ddb88")
depends=(zlib xz zstd libjpeg-turbo)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --sbindir=/usr/bin --disable-static --disable-webp --disable-cxx \
		--disable-tests --disable-contrib --disable-docs --disable-lerc --disable-libdeflate --disable-jbig
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
