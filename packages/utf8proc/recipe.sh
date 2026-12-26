name=utf8proc
version=2.12.0
release=1
summary="Unicode normalisation and case folding"
url="https://juliastrings.github.io/utf8proc/"
license="MIT"
sources=("utf8proc-$version.tar.gz::https://github.com/JuliaStrings/utf8proc/archive/refs/tags/v$version.tar.gz")
sha256=("f564011d38b2888d583d510b08e69ffa15aa117155db1b9b49ef1dfe1fa25111")
depends=(musl)

build() { make prefix=/usr CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"; }

package() { make prefix=/usr DESTDIR="$PKG" install; }
