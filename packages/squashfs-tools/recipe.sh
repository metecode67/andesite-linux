name=squashfs-tools
version=4.7.5
release=2
summary="Create and unpack squashfs file systems"
url="https://github.com/plougher/squashfs-tools"
license="GPL-2.0-or-later"
sources=("https://github.com/plougher/squashfs-tools/releases/download/$version/squashfs-tools-$version.tar.gz")
sha256=("547b7b7f4d2e44bf91b6fc554664850c69563701deab9fd9cd7e21f694c88ea6")
depends=(musl zlib xz zstd)
makedepends=(which)

# The install target also builds the tools. Use the same compressor set both times.
_make() {
	make -C squashfs-tools XZ_SUPPORT=1 ZSTD_SUPPORT=1 GZIP_SUPPORT=1 LZ4_SUPPORT=0 LZO_SUPPORT=0 \
		COMP_DEFAULT=zstd EXTRA_CFLAGS="$CFLAGS" "$@"
}

build() { _make; }

check() (
	local tmp
	tmp=$(mktemp -d)
	trap 'rm -rf -- "$tmp"' EXIT
	mkdir -p "$tmp/input/dir"
	printf 'keep\n' > "$tmp/input/top"
	printf 'omit\n' > "$tmp/input/dir/below-limit"

	squashfs-tools/mksquashfs "$tmp/input" "$tmp/depth.sqfs" -max-depth 1 -processors 1 -no-progress
	squashfs-tools/unsquashfs -processors 1 -no-progress -d "$tmp/output" "$tmp/depth.sqfs"
	cmp "$tmp/input/top" "$tmp/output/top"
	test -d "$tmp/output/dir"
	test ! -e "$tmp/output/dir/below-limit"
)

package() {
	_make INSTALL_PREFIX="$PKG/usr" INSTALL_MANPAGES_DIR="$PKG/usr/share/man/man1" USE_PREBUILT_MANPAGES=y install
}
