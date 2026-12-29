name=vim
version=9.2.1600
release=1
summary="Vi IMproved, the programmer's text editor"
url="https://www.vim.org/"
license="Vim"
sources=(
	"vim-$version.tar.gz::https://github.com/vim/vim/archive/refs/tags/v$version.tar.gz"
	"vimrc"
)
sha256=("3a3c61eb631256b2eb20f19a4f5e5b2cf1b835a992e73ca48730908c56d5b7d0")
depends=(musl ncurses)
provides=(vi)
conffiles=(/etc/vimrc)

build() {
	echo '#define SYS_VIMRC_FILE "/etc/vimrc"' >>src/feature.h
	./configure --prefix=/usr --with-features=huge --enable-gui=no --without-x --disable-nls \
		--with-compiledby="$DISTRO_NAME" --with-tlib=ncursesw --disable-gpm --disable-canberra \
		--disable-libsodium --enable-multibyte
	make
}
package() {
	make DESTDIR="$PKG" STRIP=true install
	ln -s vim "$PKG/usr/bin/vi"
	rm "$PKG/usr/share/applications/gvim.desktop" # there is no gvim
	install -Dm644 ../vimrc "$PKG/etc/vimrc"
	# translations of the tutor and menus are useless without message catalogues
	rm -rf "$PKG"/usr/share/man/??  "$PKG"/usr/share/man/??.* "$PKG"/usr/share/man/??_??
}
