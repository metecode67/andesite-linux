name=sysklogd
version=2.8.0
release=4
summary="System and kernel logger with log rotation"
url="https://github.com/troglobit/sysklogd"
license="BSD-3-Clause"
sources=("https://github.com/troglobit/sysklogd/releases/download/v$version/sysklogd-$version.tar.gz")
sha256=("67f49c6b2e9d75ce15202db815112719f4af0db8901032f0c3a0cec1b9f65551")
depends=(musl andesite-base bash gzip)
conffiles=(/etc/syslog.conf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --runstatedir=/run \
		--libdir=/usr/lib --sbindir=/usr/bin --disable-static --without-systemd --without-logger
	make
}

package() {
	make DESTDIR="$PKG" install
	install -Dm 644 "$RECIPE/syslog.conf" "$PKG/etc/syslog.conf"
	install -d "$PKG/etc/syslog.d"
	install -Dm 644 "$RECIPE/tmpfiles.conf" "$PKG/usr/lib/tmpfiles.d/sysklogd.conf"
	install -Dm 644 "$RECIPE/syslogd" "$PKG/usr/lib/dinit.d/syslogd"
}
