name=zip
version=3.0
release=2
summary="Create zip archives"
url="https://infozip.sourceforge.net/Zip.html"
license="Info-ZIP"
sources=("https://downloads.sourceforge.net/infozip/zip30.tar.gz")
sha256=("f0e8bb1f9b7eb0b01285495a2699df3a4b766784c1765a8f1aeedf63c0806369")
depends=(musl)
makedepends=(libarchive)
options=(noparallel)

build() {
	# Pre-C99 source, and a configure script that takes failed probes for missing functions.
	# With Unicode support all tools need the CRC code, which OCRCU8 links once.
	make -f unix/Makefile prefix=/usr CC="gcc -std=gnu89" BIND="gcc" LFLAGS1="$LDFLAGS" OCRCU8=crc32_.o OCRCTB= \
		CFLAGS="$CFLAGS -I. -DUNIX -DLARGE_FILE_SUPPORT -DUNICODE_SUPPORT -DHAVE_DIRENT_H -DHAVE_TERMIOS_H -DNO_BZIP2_SUPPORT" \
		zips
}
check() { sh "$RECIPE/test-verify.sh" ./zip; }

package() {
	install -Dm 755 -t "$PKG/usr/bin" zip zipnote zipsplit zipcloak
	install -Dm 644 -t "$PKG/usr/share/man/man1" man/zip.1 man/zipnote.1 man/zipsplit.1 man/zipcloak.1
	install -Dm 644 LICENSE "$PKG/usr/share/licenses/zip/LICENSE"
}
