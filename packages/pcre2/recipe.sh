name=pcre2
version=10.50
release=2
summary="Perl compatible regular expressions"
url="https://www.pcre.org/"
license="BSD-3-Clause WITH PCRE2-exception"
sources=("https://github.com/PCRE2Project/pcre2/releases/download/pcre2-$version/pcre2-$version.tar.bz2")
sha256=("7fab184d17d8f24f52deb4eb3782af7484541913cbc75295c5d292b1cf9e1a1d")
depends=(musl zlib readline bash coreutils sed)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --enable-jit --enable-pcre2-16 --enable-pcre2-32 --enable-pcre2grep-libz --enable-pcre2test-libreadline --disable-static
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
