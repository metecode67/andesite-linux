name=squashfs-tools
version=4.7.5
release=3
summary="Create and unpack squashfs file systems"
url="https://github.com/plougher/squashfs-tools"
license="GPL-2.0-or-later"
sources=("https://github.com/plougher/squashfs-tools/releases/download/$version/squashfs-tools-$version.tar.gz")
sha256=("547b7b7f4d2e44bf91b6fc554664850c69563701deab9fd9cd7e21f694c88ea6")
depends=(musl zlib xz zstd lz4)
makedepends=(which)

# The install target also builds the tools. Use the same compressor set both times.
# Third-party AppImages can use LZ4; keep Zstandard as the ISO/default compressor.
_make() {
	make -C squashfs-tools XZ_SUPPORT=1 ZSTD_SUPPORT=1 GZIP_SUPPORT=1 LZ4_SUPPORT=1 LZO_SUPPORT=0 \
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
	LC_ALL=C squashfs-tools/unsquashfs -s "$tmp/depth.sqfs" | grep -Fx 'Compression zstd'
	squashfs-tools/unsquashfs -processors 1 -no-progress -d "$tmp/output" "$tmp/depth.sqfs"
	cmp "$tmp/input/top" "$tmp/output/top"
	test -d "$tmp/output/dir"
	test ! -e "$tmp/output/dir/below-limit"

	# Exercise compressed file data as well as metadata, as AppImage extraction does.
	awk 'BEGIN { for (i = 0; i < 12000; i++) print "Andesite LZ4 compression fixture" }' > "$tmp/input/data"
	squashfs-tools/mksquashfs "$tmp/input" "$tmp/lz4.sqfs" -comp lz4 -processors 1 -no-progress
	LC_ALL=C squashfs-tools/unsquashfs -s "$tmp/lz4.sqfs" | grep -Fx 'Compression lz4'
	squashfs-tools/unsquashfs -processors 1 -no-progress -d "$tmp/lz4-output" "$tmp/lz4.sqfs"
	cmp "$tmp/input/data" "$tmp/lz4-output/data"
	cmp "$tmp/input/dir/below-limit" "$tmp/lz4-output/dir/below-limit"
)

package() {
	_make INSTALL_PREFIX="$PKG/usr" INSTALL_MANPAGES_DIR="$PKG/usr/share/man/man1" USE_PREBUILT_MANPAGES=y install
}
