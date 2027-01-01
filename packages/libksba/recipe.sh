name=libksba
version=1.6.7
release=2
summary="Library for X.509 certificates and CMS"
url="https://gnupg.org/"
license="LGPL-3.0-or-later OR GPL-2.0-or-later"
sources=("https://gnupg.org/ftp/gcrypt/libksba/libksba-$version.tar.bz2")
sha256=("cf72510b8ebb4eb6693eef765749d83677a03c79291a311040a5bfd79baab763")
depends=(libgpg-error bash coreutils grep sed)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-doc
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
