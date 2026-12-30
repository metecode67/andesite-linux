name=ffmpeg
version=9.1
release=2
summary="Audio and video codecs, formats and tools"
url="https://ffmpeg.org/"
license="GPL-3.0-or-later"
sources=("https://ffmpeg.org/releases/ffmpeg-$version.tar.xz")
sha256=("1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433")
depends=(zlib bzip2 xz openssl dav1d libwebp alsa-lib libva libdrm)
makedepends=(nasm)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --shlibdir=/usr/lib --enable-shared --disable-static \
		--enable-gpl --enable-version3 --disable-debug --disable-stripping --disable-htmlpages --disable-podpages --disable-txtpages \
		--disable-autodetect --enable-zlib --enable-bzlib --enable-lzma --enable-openssl \
		--enable-libdav1d --enable-libwebp --enable-alsa --enable-libdrm --enable-vaapi --disable-ffplay \
		--extra-cflags="$CFLAGS" --extra-ldflags="$LDFLAGS"
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
	cd "$PKG/usr/share/ffmpeg" && rm -rf ./examples
}
