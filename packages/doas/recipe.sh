name=doas
version=6.8.2
release=2
summary="Run commands as another user"
url="https://github.com/Duncaen/OpenDoas"
license="BSD-2-Clause AND ISC"
sources=(
	"opendoas-$version.tar.gz::https://github.com/Duncaen/OpenDoas/archive/refs/tags/v$version.tar.gz"
	"doas.conf"
)
sha256=("6da058a0e70b7543bc60624389b0b00b686189ec933828c522bf8b2600495a67")
depends=(musl bash)
makedepends=(bison)
conffiles=(/etc/doas.conf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --without-pam --with-shadow --with-timestamp
	make
}
package() {
	make DESTDIR="$PKG" install
	chmod 4755 "$PKG/usr/bin/doas"
	rm -rf "$PKG/etc/pam.d"
	install -Dm600 ../doas.conf "$PKG/etc/doas.conf"
}
