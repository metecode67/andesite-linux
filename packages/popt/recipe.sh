name=popt
version=1.19
release=1
summary="Command line option parsing library"
url="https://github.com/rpm-software-management/popt"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/v3.23/popt-$version.tar.gz")
sha256=("c25a4838fc8e4c1c8aacb8bd620edb3084a3d63bf8987fdad3ca2758c63240f9")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-nls
	make
}

package() { make DESTDIR="$PKG" install; }
