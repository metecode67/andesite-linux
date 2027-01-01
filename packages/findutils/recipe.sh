name=findutils
version=4.11.0
release=3
summary="find, xargs and locate"
url="https://www.gnu.org/software/findutils/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/findutils/findutils-$version.tar.xz")
sha256=("bfd19cb06cc71f3352d567e90284d8cdac02ac89774bbeadf0b533b0c11432fd")
depends=(musl bash coreutils sed)

build() {
	./configure --prefix=/usr --libexecdir=/usr/lib/findutils --localstatedir=/var/lib/locate \
		--disable-nls --without-selinux
	make
}
# musl reads the path that test-fstatat passes as a null pointer, which POSIX leaves undefined.
check() {
	make -k check XFAIL_TESTS=test-fstatat
	sh "$RECIPE/test-updatedb-output.sh"
}
package() { make DESTDIR="$PKG" install; }
