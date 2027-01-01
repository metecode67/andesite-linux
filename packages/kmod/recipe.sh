name=kmod
version=34.4
release=4
summary="Kernel module tools: modprobe, depmod, lsmod and libkmod"
url="https://git.kernel.org/pub/scm/utils/kernel/kmod/kmod.git"
license="LGPL-2.1-or-later AND GPL-2.0-or-later"
sources=("https://cdn.kernel.org/pub/linux/utils/kernel/kmod/kmod-$version.tar.xz")
sha256=("4c7942dda4793d08f975270322db582c9701438afd4d76ed9e6e7cf4094cb967")
depends=(musl zstd xz)
makedepends=(pkgconf scdoc autoconf automake libtool)

# The gtk-doc rules are only for the optional library documentation; remove them
# so aclocal/automake do not need gtk-doc installed.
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
