name=dillo
version=3.3.0
release=2
summary="Small and fast graphical web browser"
url="https://dillo-browser.org/"
license="GPL-3.0-or-later"
sources=("dillo-$version.tar.gz::https://ftp.debian.org/debian/pool/main/d/dillo/dillo_$version.orig.tar.gz")
sha256=("db1863261d5efbd27b090e430c88064082b891cea1edf7a14e234cca51754f60")
provides=(web-browser)
conffiles=(/etc/dillo/dillorc /etc/dillo/domainrc /etc/dillo/dpidrc /etc/dillo/hsts_preload /etc/dillo/keysrc)
depends=(fltk openssl libpng libjpeg-turbo libwebp zlib ca-certificates perl coreutils)

build() {
	./configure --prefix=/usr --sbindir=/usr/bin --sysconfdir=/etc --enable-experimental-fltk \
		--disable-xembed --enable-tls --enable-openssl --disable-mbedtls --with-ca-certs-file=/etc/ssl/certs/ca-certificates.crt
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
	sed -i 's/^#font_\(serif\|sans_serif\|cursive\|fantasy\)="DejaVu.*/font_\1="Inter Variable"/; s/^#font_monospace="DejaVu.*/font_monospace="JetBrains Mono"/' \
		"$PKG/etc/dillo/dillorc"
	# It has to be a handler for links to be their default.
	grep -q '^MimeType=' "$PKG/usr/share/applications/dillo.desktop" ||
		echo 'MimeType=text/html;application/xhtml+xml;x-scheme-handler/http;x-scheme-handler/https;' >> "$PKG/usr/share/applications/dillo.desktop"
}
