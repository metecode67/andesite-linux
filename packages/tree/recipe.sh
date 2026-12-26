name=tree
version=2.3.2
release=1
summary="Lists directories as a tree"
url="https://oldmanprogrammer.net/source.php?dir=projects/tree"
license="GPL-2.0-or-later"
sources=("tree-$version.tar.gz::https://github.com/Old-Man-Programmer/tree/archive/refs/tags/$version.tar.gz")
sha256=("22cf32e84e3eb508d97a9e991c2c3cc006b9dcf4afed201d96311c5c57d08fcf")
depends=(musl)

build() { make CFLAGS="$CFLAGS -DLINUX -D_GNU_SOURCE -D_LARGEFILE64_SOURCE -D_FILE_OFFSET_BITS=64" LDFLAGS="$LDFLAGS"; }
package() { make PREFIX="$PKG/usr" MANDIR="$PKG/usr/share/man" install; }
