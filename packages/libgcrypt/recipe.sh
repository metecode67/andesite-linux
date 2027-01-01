name=libgcrypt
version=1.12.5
release=2
summary="Cryptographic library of GnuPG"
url="https://gnupg.org/"
license="LGPL-2.1-or-later"
sources=("https://gnupg.org/ftp/gcrypt/libgcrypt/libgcrypt-$version.tar.bz2")
sha256=("e44f3071bd66b6b06b7982af42bef28001984f7ea240f9fa74b575202686cbdd")
depends=(libgpg-error bash coreutils grep sed)

build() {
	./configure --prefix=/usr --sbindir=/usr/bin --libdir=/usr/lib --disable-static --disable-doc
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
