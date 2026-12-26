name=sed
version=4.10
release=1
summary="Stream editor"
url="https://www.gnu.org/software/sed/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/sed/sed-$version.tar.xz")
sha256=("b8e72182b2ec96a3574e2998c47b7aaa64cc20ce000d8e9ac313cc07cecf28c7")
depends=(musl)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin --disable-nls --without-selinux
	make
}
check() { make check; }
package() { make DESTDIR="$PKG" install; }
