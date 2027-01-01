name=musl
version=1.2.6
release=4
summary="The C library, with the dynamic linker"
url="https://musl.libc.org/"
license="MIT"
sources=(
	"https://distfiles.alpinelinux.org/distfiles/edge/musl-$version.tar.gz"
	"getent.c"
	"getconf.c"
	"iconv.c"
	"ldconfig"
)
sha256=("d585fd3b613c66151fc3249e8ed44f77020cb5e6c1e635a616d3f9f82460512a")
depends=()
makedepends=(linux-headers)
provides=(libc)

build() {
	# The dynamic linker must not depend on the stack protector being set up,
	# which musl's build already takes care of per file.
	./configure --prefix=/usr --syslibdir=/usr/lib --build="$TARGET"
	make
	local t
	for t in getent getconf iconv; do
		gcc $CFLAGS -std=c11 -Wall -Wextra -D_GNU_SOURCE $LDFLAGS -o $t ../$t.c
	done
}
check() {
	./getent passwd root
	[ "$(./getconf PAGESIZE)" = 4096 ]
	[ "$(printf 'na\303\257ve' | ./iconv -f UTF-8 -t ISO-8859-1 | od -An -tx1 | tr -d ' ')" = 6e61ef7665 ]
	sh "$RECIPE/test-iconv.sh" ./iconv
}
package() {
	make DESTDIR="$PKG" install
	ln -sf libc.so "$PKG/usr/lib/ld-musl-x86_64.so.1"
	mkdir -p "$PKG/usr/bin"
	# libc.so is its own ldd when called by that name
	ln -s ../lib/libc.so "$PKG/usr/bin/ldd"
	install -m755 getent getconf iconv ../ldconfig "$PKG/usr/bin/"
}
