name=curl
version=8.24.0
release=2
summary="Transfer data with URLs: tool and library"
url="https://curl.se/"
license="curl"
sources=("https://curl.se/download/curl-$version.tar.xz")
sha256=("fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174")
depends=(musl openssl nghttp2 zlib zstd ca-certificates bash coreutils sed)
makedepends=(pkgconf perl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static \
		--with-openssl --with-nghttp2 --with-zlib --with-zstd --without-brotli --without-libpsl \
		--with-ca-bundle=/etc/ssl/cert.pem --without-ca-path \
		--enable-threaded-resolver --enable-ipv6 --disable-ldap --disable-ldaps --enable-versioned-symbols
	make
}
package() { make DESTDIR="$PKG" install; }
