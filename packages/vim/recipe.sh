name=vim
version=9.2.1651
release=5
summary="Vi IMproved, the programmer's text editor"
url="https://www.vim.org/"
license="Vim"
sources=(
	"vim-$version.tar.gz::https://github.com/vim/vim/archive/refs/tags/v$version.tar.gz"
	"vimrc"
)
sha256=("f417e4f9da84bb0d76b09c497ba29bb91619cda6afbcc95ff29e8bdcf84afb82")
depends=(musl ncurses bash coreutils)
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
	ln -s vim.1 "$PKG/usr/share/man/man1/vi.1"
	rm "$PKG/usr/share/applications/gvim.desktop" # there is no gvim
	install -Dm644 ../vimrc "$PKG/etc/vimrc"
	# translations of the tutor and menus are useless without message catalogues
	rm -rf "$PKG"/usr/share/man/??  "$PKG"/usr/share/man/??.* "$PKG"/usr/share/man/??_??
}
