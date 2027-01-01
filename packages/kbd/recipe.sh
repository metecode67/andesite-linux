name=kbd
version=2.10.0
release=3
summary="Keyboard maps and fonts for the text console"
url="https://kbd-project.org/"
license="GPL-2.0-or-later"
sources=("https://cdn.kernel.org/pub/linux/utils/kbd/kbd-$version.tar.xz")
sha256=("6e5ca4f8d76ee9e3a8db700b667f13e12aac9933828a64e1aaad93d26be9b479")
depends=(musl gzip bash coreutils)
makedepends=(bison flex pkgconf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --datadir=/usr/share/kbd \
		--mandir=/usr/share/man --localedir=/usr/share/locale \
		--disable-vlock --disable-nls --disable-tests
	make
}

package() {
	make DESTDIR="$PKG" install
	# Maps for other hardware.
	rm -rf "${PKG:?}"/usr/share/kbd/keymaps/{amiga,atari,mac,sun,ppc}
	# loadkeys checks the keymaps root before searching subdirectories.
	# Resolve bare names that occur in several i386 layouts to the standard maps.
	local keymaps="$PKG/usr/share/kbd/keymaps"
	ln -s i386/qwerty/es.map.gz "$keymaps/es.map.gz"
	ln -s i386/qwertz/cz.map.gz "$keymaps/cz.map.gz"
	ln -s i386/qwerty/trf.map.gz "$keymaps/trf.map.gz"
}
