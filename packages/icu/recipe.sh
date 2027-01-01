name=icu
version=79.1
release=2
summary="Unicode and internationalization library"
url="https://icu.unicode.org/"
license="Unicode-3.0"
sources=("https://github.com/unicode-org/icu/releases/download/release-$version/icu4c-$version-sources.tgz")
sha256=("06fa63ecb521048f8082f12ad988f6b678d90cbd88aafce24cbc94902b191d99")
depends=(gcc-libs bash coreutils sed)

build() {
	unset TARGET	# a variable of its makefiles
	cd source
	./configure --prefix=/usr --sbindir=/usr/bin --libdir=/usr/lib --mandir=/usr/share/man \
		--disable-static --disable-samples --disable-tests --with-data-packaging=library
	make -j"$JOBS"
}

package() { env -u TARGET make -C source DESTDIR="$PKG" install; }
