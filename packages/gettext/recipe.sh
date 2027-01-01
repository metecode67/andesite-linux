name=gettext
version=1.0
release=2
summary="Tools for translating programs"
url="https://www.gnu.org/software/gettext/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/gettext/gettext-$version.tar.xz")
sha256=("71132a3fb71e68245b8f2ac4e9e97137d3e5c02f415636eb508ae607bc01add7")
depends=(musl gcc-libs ncurses bash coreutils diffutils findutils grep sed tar gzip bzip2 xz autoconf automake python)

# The run-time half (libintl) is part of musl; only the tools are packaged.
build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-nls \
		--disable-java --disable-csharp --disable-d --disable-openmp --disable-acl \
		--with-included-gettext=no --without-emacs --without-git --without-cvs \
		--with-included-libxml --with-included-libunistring
	make
}
package() {
	make DESTDIR="$PKG" install
	rm -f "$PKG"/usr/lib/libintl.* "$PKG/usr/include/libintl.h"
	rm -rf "$PKG/usr/share/doc"
}
