name=libevent
version=2.1.13
release=1
summary="Event notification library"
url="https://libevent.org/"
license="BSD-3-Clause"
sources=("https://github.com/libevent/libevent/releases/download/release-$version-stable/libevent-$version-stable.tar.gz")
sha256=("f7e9383b8c0baa81b687e5b5eecc01beefaf1b19b64151d95ed61647fe7a315c")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-openssl --disable-samples
	make
}
package() {
	make DESTDIR="$PKG" install
	rm -f "$PKG/usr/bin/event_rpcgen.py"
}
