name=nano
version=9.4
release=2
summary="Small and friendly text editor"
url="https://www.nano-editor.org/"
license="GPL-3.0-or-later"
sources=("https://mirrors.kernel.org/gnu/nano/nano-$version.tar.xz")
sha256=("f3b688f50d7458cd6cfcea1200a8dad7405fe92da7036200eb7ecf42480c99be")
depends=(musl ncurses file)
conffiles=(/etc/nanorc)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --disable-nls --enable-utf8
	make
}
check() (
	# Ask the installed editor to list syntaxes from this stage, never the host.
	PKG=$(mktemp -d)
	trap 'rm -rf -- "$PKG"' EXIT
	package
	cd "$PKG"
	sed 's|/usr/share/nano/|./usr/share/nano/|g' etc/nanorc >staged.nanorc
	usr/bin/nano --rcfile "$PWD/staged.nanorc" --listsyntaxes >syntaxes
	grep -qw python syntaxes
	grep -qw sh syntaxes
)
package() {
	make DESTDIR="$PKG" install
	install -Dm644 doc/sample.nanorc "$PKG/etc/nanorc"
	sed -i -e 's,^# \(include /usr/share/nano/\*\.nanorc\)$,\1,' \
		-e 's/^# \(set autoindent\|set constantshow\|set positionlog\|set tabsize 8\)/\1/' "$PKG/etc/nanorc"
	rm -rf "$PKG/usr/share/doc"
}
