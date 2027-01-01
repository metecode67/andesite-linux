name=libpsl
version=0.22.0
release=2
summary="Public Suffix List library"
url="https://github.com/rockdaboot/libpsl"
license="MIT"
sources=("https://github.com/rockdaboot/libpsl/releases/download/$version/libpsl-$version.tar.gz")
sha256=("c45c3aa17576b99873e05a9b09a44041b065bbfa390e6d474d06fbfaeb9c7722")
depends=(icu python coreutils)
makedepends=(python)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --enable-runtime=libicu --enable-builtin
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
