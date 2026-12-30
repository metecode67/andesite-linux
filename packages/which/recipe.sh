name=which
version=2.26
release=1
summary="Show the full path of commands"
url="https://www.gnu.org/software/which/"
license="GPL-3.0-or-later"
sources=("https://ftp.gnu.org/gnu/which/which-$version.tar.gz")
sha256=("758dc7d6fb44b9a2812a2884cacc6d19227dd3258d165357381a752cfa94f4b2")
depends=(musl)

build() {
	# Its getopt.h declares getopt() without parameters, an error in C23.
	./configure --prefix=/usr CFLAGS="$CFLAGS -std=gnu17"
	make
}
package() { make DESTDIR="$PKG" install; }
