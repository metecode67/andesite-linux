name=tree
version=2.3.2
release=2
summary="Lists directories as a tree"
url="https://oldmanprogrammer.net/source.php?dir=projects/tree"
license="GPL-2.0-or-later"
sources=("tree-$version.tar.gz::https://github.com/Old-Man-Programmer/tree/archive/refs/tags/$version.tar.gz")
sha256=("22cf32e84e3eb508d97a9e991c2c3cc006b9dcf4afed201d96311c5c57d08fcf")
depends=(musl)

build() { make CFLAGS="$CFLAGS -DLINUX -D_GNU_SOURCE -D_LARGEFILE64_SOURCE -D_FILE_OFFSET_BITS=64" LDFLAGS="$LDFLAGS"; }
check() (
	local bin="$PWD/tree" tmp result status=0
	tmp=$(mktemp -d)
	trap 'rm -rf -- "$tmp"' EXIT
	cd "$tmp"
	mkdir first last full
	touch full/one full/two

	local first='{"type":"directory","name":"first"}' last='{"type":"directory","name":"last"}'
	result=$("$bin" -Ji --noreport first last)
	test "$result" = "[$first,$last]"

	local limited='{"type":"directory","name":"full","contents":[{"error": "2 entries exceeds filelimit, not opening dir"}]}'
	local missing='{"type":"unknown","name":"missing","contents":[{"error": "error opening dir"}]}'
	result=$("$bin" -Ji --noreport --filelimit 1 full missing last) || status=$?
	test "$status" -eq 2
	test "$result" = "[$limited,$missing,$last]"
)

package() { make PREFIX="$PKG/usr" MANDIR="$PKG/usr/share/man" install; }
