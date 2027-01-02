name=autoconf
version=2.73
release=2
summary="Produces shell scripts that configure source packages"
url="https://www.gnu.org/software/autoconf/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/autoconf/autoconf-$version.tar.xz")
sha256=("9fd672b1c8425fac2fa67fa0477b990987268b90ff36d5f016dae57be0d6b52e")
depends=(bash m4 perl coreutils grep sed)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
