name=tmux
version=3.8a
release=2
summary="Terminal multiplexer"
url="https://github.com/tmux/tmux"
license="ISC"
sources=("https://github.com/tmux/tmux/releases/download/$version/tmux-$version.tar.gz")
sha256=("fabf29af2d69e2760f3d07aed912f281907290a25ec4459e31e4b8cff154d0c9")
depends=(musl ncurses libevent utf8proc bash)
makedepends=(pkgconf bison)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --enable-utf8proc
	make
}
package() { make DESTDIR="$PKG" install; }
