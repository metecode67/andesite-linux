name=xxhash
version=0.8.4
release=2
summary="Very fast non-cryptographic hash"
url="https://xxhash.com/"
license="BSD-2-Clause"
sources=("xxhash-$version.tar.gz::https://github.com/Cyan4973/xxHash/archive/refs/tags/v$version.tar.gz")
sha256=("5738270935e7c3d38a79b3adf7c9692566ce7895a25f67de43ad52ab504acd32")
depends=(musl)

build() { make prefix=/usr libdir=/usr/lib DISPATCH=0; }
check() { sh "$RECIPE/test-stdin-name.sh" "$PWD/xxhsum"; }
package() { make DESTDIR="$PKG" prefix=/usr libdir=/usr/lib MANDIR=/usr/share/man/man1 DISPATCH=0 install; }
