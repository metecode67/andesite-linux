name=libgpg-error
version=1.62
release=2
summary="Error codes and helpers for GnuPG libraries"
url="https://gnupg.org/"
license="LGPL-2.1-or-later"
sources=("https://gnupg.org/ftp/gcrypt/libgpg-error/libgpg-error-$version.tar.bz2")
sha256=("d83366a8b18ed79fcd8225bf5711bf7091edde40728b6a490b8ad0a7c012efd7")
depends=(musl bash coreutils grep sed)

build() {
	./configure --prefix=/usr --sbindir=/usr/bin --libdir=/usr/lib --disable-static --disable-doc --enable-install-gpg-error-config --disable-nls --disable-languages --disable-tests
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
