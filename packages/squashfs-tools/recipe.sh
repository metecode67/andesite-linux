name=squashfs-tools
version=4.6.1
release=1
summary="Create and unpack squashfs file systems"
url="https://github.com/plougher/squashfs-tools"
license="GPL-2.0-or-later"
sources=("squashfs-tools-$version.tar.gz::https://github.com/plougher/squashfs-tools/archive/refs/tags/$version.tar.gz")
sha256=("9c4974e07c61547dae14af4ed1f358b7d04618ae194e54d6be72ee126f0d2f53")
depends=(musl zlib xz zstd)
makedepends=(which)

build() {
	make -C squashfs-tools XZ_SUPPORT=1 ZSTD_SUPPORT=1 GZIP_SUPPORT=1 LZ4_SUPPORT=0 LZO_SUPPORT=0 \
		COMP_DEFAULT=zstd EXTRA_CFLAGS="$CFLAGS"
}

package() {
	make -C squashfs-tools INSTALL_PREFIX="$PKG/usr" INSTALL_MANPAGES_DIR="$PKG/usr/share/man/man1" USE_PREBUILT_MANPAGES=y install
}
