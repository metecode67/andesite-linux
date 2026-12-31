name=dosfstools
version=4.2
release=2
summary="Make and check FAT file systems"
url="https://github.com/dosfstools/dosfstools"
license="GPL-3.0-or-later"
sources=("https://github.com/dosfstools/dosfstools/releases/download/v$version/dosfstools-$version.tar.gz")
sha256=("64926eebf90092dca21b14259a5301b7b98e7b1943e8a201c7d726084809b527")
depends=(musl)

build() {
	./configure --prefix=/usr --sbindir=/usr/bin --enable-compat-symlinks --without-iconv
	make
}

# A CP850 volume label can occupy 11 bytes on disk even when its UTF-8
# spelling is longer. Exercise both entry points using only a regular image.
check() (
	local tmp label=ÉÉÉÉÉÉÉÉÉÉÉ
	tmp=$(mktemp -d)
	trap 'rm -rf -- "$tmp"' EXIT
	export LC_ALL=C.UTF-8

	src/mkfs.fat -C -n "$label" "$tmp/fat.img" 1440
	test "$(src/fatlabel "$tmp/fat.img")" = "$label"
	src/fatlabel "$tmp/fat.img" ÉÉÉÉÉÉ
	test "$(src/fatlabel "$tmp/fat.img")" = ÉÉÉÉÉÉ
	if src/fatlabel "$tmp/fat.img" "${label}É"; then
		echo "fatlabel accepted a 12-byte label" >&2
		exit 1
	fi
	test "$(src/fatlabel "$tmp/fat.img")" = ÉÉÉÉÉÉ
	src/fsck.fat -n "$tmp/fat.img"
)

package() { make DESTDIR="$PKG" install; }
