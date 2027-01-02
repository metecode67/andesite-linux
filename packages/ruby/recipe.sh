name=ruby
version=4.0.10
release=2
summary="Ruby programming language"
url="https://www.ruby-lang.org/"
license="Ruby OR BSD-2-Clause"
sources=("https://cache.ruby-lang.org/pub/ruby/${version%.*}/ruby-$version.tar.xz")
sha256=("1537f7a6003c436546ecab6b48b6e7725a9af2328f45a8af7f42f41c5df90ab8")
depends=(openssl zlib libffi libyaml gcc-libs coreutils)

build() {
	./configure --prefix=/usr --sbindir=/usr/bin --libdir=/usr/lib --sysconfdir=/etc --localstatedir=/var \
		--enable-shared --disable-static --disable-install-doc --disable-yjit --disable-zjit --disable-rpath
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
