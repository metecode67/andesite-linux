name=rsync
version=3.5.3
release=3
summary="Fast incremental file transfer"
url="https://rsync.samba.org/"
license="GPL-3.0-or-later"
sources=("https://download.samba.org/pub/rsync/src/rsync-$version.tar.gz")
sha256=("5e7bf581746e89bceb8f07ee0737e8e507ce8502a939354a24da1411c4dc8446")
depends=(musl zlib zstd lz4 popt openssl bash coreutils)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --disable-xxhash --without-included-popt \
		--without-included-zlib --enable-acl-support=no --enable-xattr-support \
		--with-rrsync=no --disable-idn
	make
}
package() { make DESTDIR="$PKG" install; }
