name=libassuan
version=3.0.2
release=2
summary="Library for the protocol between the parts of GnuPG"
url="https://gnupg.org/"
license="LGPL-2.1-or-later"
sources=("https://gnupg.org/ftp/gcrypt/libassuan/libassuan-$version.tar.bz2")
sha256=("d2931cdad266e633510f9970e1a2f346055e351bb19f9b78912475b8074c36f6")
depends=(libgpg-error bash coreutils grep sed)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-doc
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
