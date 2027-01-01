name=rsync
version=3.5.2
release=2
summary="Fast incremental file transfer"
url="https://rsync.samba.org/"
license="GPL-3.0-or-later"
sources=("https://download.samba.org/pub/rsync/src/rsync-$version.tar.gz")
sha256=("a10d591825251e070f74c98df3daad195def4ed81b4a2de16169026aea33f6c8")
depends=(musl zlib zstd lz4 popt openssl bash coreutils)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --disable-xxhash --without-included-popt \
		--without-included-zlib --enable-acl-support=no --enable-xattr-support \
		--with-rrsync=no --disable-idn
	make
}
package() { make DESTDIR="$PKG" install; }
