name=dinit
version=0.23.0
release=2
summary="Service manager and init with dependencies and supervision"
url="https://davmac.org/projects/dinit/"
license="Apache-2.0"
sources=("https://github.com/davmac314/dinit/releases/download/v$version/dinit-$version.tar.xz")
sha256=("b99067eb85f6e69c7e1411b6e0956ea1ae0831598bae5a4361ebef87317c326e")
depends=(musl gcc-libs)
makedepends=(m4)

build() {
	# dinit uses std::allocator::construct, which C++20 (the default of GCC 16) removed.
	CXXFLAGS+=" -std=gnu++17"
	./configure --prefix=/usr --sbindir=/usr/bin --syscontrolsocket=/run/dinitctl \
		--enable-shutdown --enable-cgroups --disable-capabilities --disable-strip
	make
}

check() { make check; }

package() {
	make DESTDIR="$PKG" install
	ln -s dinit "$PKG/usr/bin/init"
}
