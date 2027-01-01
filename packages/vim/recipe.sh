name=vim
version=9.2.1646
release=4
summary="Vi IMproved, the programmer's text editor"
url="https://www.vim.org/"
license="Vim"
sources=(
	"vim-$version.tar.gz::https://github.com/vim/vim/archive/refs/tags/v$version.tar.gz"
	"vimrc"
)
sha256=("17a6054b766d0ccc4ae20277ec2b55575e21a366b46446ee7397f99375bf86c7")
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
