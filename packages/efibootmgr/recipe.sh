name=efibootmgr
version=18
release=1
summary="Manage the UEFI boot menu"
url="https://github.com/rhboot/efibootmgr"
license="GPL-2.0-or-later"
sources=("efibootmgr-$version.tar.gz::https://github.com/rhboot/efibootmgr/archive/refs/tags/$version.tar.gz")
sha256=("442867d12f8525034a404fc8af3036dba8e1fc970998af2486c3b940dfad0874")
depends=(musl efivar popt)
makedepends=(pkgconf)

build() { make EFIDIR=andesite sbindir=/usr/bin OPTIMIZE="$CFLAGS"; }

package() { make EFIDIR=andesite sbindir=/usr/bin DESTDIR="$PKG" install; }
