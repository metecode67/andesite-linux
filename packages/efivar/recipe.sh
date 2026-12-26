name=efivar
version=39
release=1
summary="Library and tool for UEFI variables"
url="https://github.com/rhboot/efivar"
license="LGPL-2.1-or-later"
sources=("efivar-$version.tar.gz::https://github.com/rhboot/efivar/archive/refs/tags/$version.tar.gz")
sha256=("c9edd15f2eeeea63232f3e669a48e992c7be9aff57ee22672ac31f5eca1609a6")
depends=(musl)
makedepends=(pkgconf bsd-compat-headers)

build() {
	# The manual pages need mandoc; the programs do not.
	sed -i 's/^SUBDIRS := .*/SUBDIRS := src/' Makefile
	make -j1 PREFIX=/usr LIBDIR=/usr/lib ERRORS= OPTIMIZE="$CFLAGS" CCLDFLAGS="$LDFLAGS"
}

package() { make -j1 PREFIX=/usr LIBDIR=/usr/lib DESTDIR="$PKG" ERRORS= install; }
