name=kmod
version=34
release=3
summary="Kernel module tools: modprobe, depmod, lsmod and libkmod"
url="https://git.kernel.org/pub/scm/utils/kernel/kmod/kmod.git"
license="LGPL-2.1-or-later AND GPL-2.0-or-later"
sources=("https://cdn.kernel.org/pub/linux/utils/kernel/kmod/kmod-$version.tar.xz")
sha256=("12e7884484151fbd432b6a520170ea185c159f4393c7a2c2a886ab820313149a")
depends=(musl zstd xz)
makedepends=(pkgconf scdoc autoconf automake libtool)

# The archive has dangling links to the helper scripts of the packager's automake and gtk-doc.
# autoreconf puts the first in place. Those of gtk-doc are only for the documentation of
# the library, but aclocal and automake stop when they cannot read them.
prepare() {
	rm m4/gtk-doc.m4 libkmod/docs/gtk-doc.make
	: >libkmod/docs/gtk-doc.make
	autoreconf -fi
}
build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib \
		--sbindir=/usr/bin --with-module-directory=/usr/lib/modules \
		--with-zstd --with-xz --disable-static
	make
}

package() { make DESTDIR="$PKG" install; }
