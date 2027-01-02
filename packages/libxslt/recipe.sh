name=libxslt
version=1.1.45
release=2
summary="XSLT processor"
url="https://gitlab.gnome.org/GNOME/libxslt"
license="MIT"
sources=("https://download.gnome.org/sources/libxslt/${version%.*}/libxslt-$version.tar.xz")
sha256=("9acfe68419c4d06a45c550321b3212762d92f41465062ca4ea19e632ee5d216e")
depends=(libxml2 bash coreutils sed)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --without-python --without-crypto
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
