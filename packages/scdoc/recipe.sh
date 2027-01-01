name=scdoc
version=1.11.5
release=2
summary="Man page generator"
url="https://sr.ht/~sircmpwn/scdoc/"
license="MIT"
sources=("https://distfiles.alpinelinux.org/distfiles/edge/scdoc-$version.tar.gz")
sha256=("98780bbdf16c1bce89ef3a8c0f537ac6e4ea77087b609e7698857614488a2a62")
depends=(musl)

build() { make PREFIX=/usr LDFLAGS="$LDFLAGS"; }

check() {
	make check
	sh "$RECIPE/test-output.sh" ./scdoc
}

package() { make PREFIX=/usr DESTDIR="$PKG" install; }
