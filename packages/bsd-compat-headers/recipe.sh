name=bsd-compat-headers
version=14.3
release=2
summary="sys/queue.h, sys/tree.h and sys/cdefs.h for sources from the BSDs"
url="https://www.freebsd.org/"
license="BSD-2-Clause AND BSD-3-Clause AND MIT"
sources=(
	"freebsd-14.3.0-queue.h::https://raw.githubusercontent.com/freebsd/freebsd-src/release/14.3.0/sys/sys/queue.h"
	"freebsd-14.3.0-tree.h::https://raw.githubusercontent.com/freebsd/freebsd-src/release/14.3.0/sys/sys/tree.h"
	"cdefs.h"
)
sha256=(
	"f4895e3567c8a78b06a5a81f9361572597ceab257e750ba95cbbb8cb4b3a1452"
	"bf03fea3c344fec4aefdddb565578eac35bd016ee93a973f608031556acd0e7b"
)
depends=()

prepare() {
	# The FreeBSD pointer tag code aliases pointer storage through an integer.
	# Keep both replacements local to tree.h: musl uses __unused as a field.
	sed -i \
		-e '/^#include <sys\/cdefs.h>$/a\
#include <stddef.h>\
#include <stdint.h>\
typedef uintptr_t __tree_uintptr_t __attribute__((__may_alias__));' \
		-e 's/\<__uintptr_t\>/__tree_uintptr_t/g' \
		-e 's/\<__unused\>/__attribute__((__unused__))/g' \
		freebsd-14.3.0-tree.h
}

check() (
	PKG=$(mktemp -d)
	trap 'rm -rf -- "$PKG"' EXIT
	package
	"${CC:-cc}" $CFLAGS -std=c17 -Werror=strict-aliasing -I"$PKG/usr/include" \
		"$RECIPE/test-tree.c" $LDFLAGS -o "$PKG/check-tree"
	"$PKG/check-tree"
)

package() {
	install -Dm644 freebsd-14.3.0-queue.h "$PKG/usr/include/sys/queue.h"
	install -Dm644 freebsd-14.3.0-tree.h "$PKG/usr/include/sys/tree.h"
	install -Dm644 cdefs.h "$PKG/usr/include/sys/cdefs.h"
}
