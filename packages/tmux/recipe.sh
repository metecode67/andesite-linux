name=tmux
version=3.8b
release=3
summary="Terminal multiplexer"
url="https://github.com/tmux/tmux"
license="ISC"
sources=("https://github.com/tmux/tmux/releases/download/$version/tmux-$version.tar.gz")
sha256=("689bbbcd98b9c70fdca7b40227548ee4d55bf158899a29e9002bdbe011e10e88")
depends=(musl ncurses libevent utf8proc bash)
makedepends=(pkgconf bison)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --enable-utf8proc
	make
}
package() { make DESTDIR="$PKG" install; }
