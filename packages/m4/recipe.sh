name=m4
version=1.4.21
release=1
summary="Macro processor"
url="https://www.gnu.org/software/m4/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/m4/m4-$version.tar.xz")
sha256=("f25c6ab51548a73a75558742fb031e0625d6485fe5f9155949d6486a2408ab66")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
