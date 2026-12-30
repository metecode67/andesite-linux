name=lsof
version=4.99.7
release=1
summary="List open files and the processes using them"
url="https://github.com/lsof-org/lsof"
license="lsof"
sources=("https://github.com/lsof-org/lsof/releases/download/$version/lsof-$version.tar.gz")
sha256=("4a10391aab0b8ce1f539e82a1966693b2a6cf225972a6504ebb7ec4fa71675de")
depends=(musl)
makedepends=(linux-headers mandoc)

build() {
	sed -i "s/^\tsoelim /\tmsoelim /" Makefile.in Makefile.am	# mandoc's name for it
	./configure --prefix=/usr --libdir=/usr/lib --disable-static
	make
}
package() { make DESTDIR="$PKG" install; }
