name=readline
version=8.3.6
release=1
summary="Line editing library"
url="https://tiswww.case.edu/php/chet/readline/rltop.html"
license="GPL-3.0-or-later"
sources=(
	"https://mirrors.kernel.org/gnu/readline/readline-8.3.tar.gz"
	"https://mirrors.kernel.org/gnu/readline/readline-8.3-patches/readline83-001"
	"https://mirrors.kernel.org/gnu/readline/readline-8.3-patches/readline83-002"
	"https://mirrors.kernel.org/gnu/readline/readline-8.3-patches/readline83-003"
	"https://mirrors.kernel.org/gnu/readline/readline-8.3-patches/readline83-004"
	"https://mirrors.kernel.org/gnu/readline/readline-8.3-patches/readline83-005"
	"https://mirrors.kernel.org/gnu/readline/readline-8.3-patches/readline83-006"
	"inputrc"
)
sha256=(
	"fe5383204467828cd495ee8d1d3c037a7eba1389c22bc6a041f627976f9061cc"
	"21f0a03106dbe697337cd25c70eb0edbaa2bdb6d595b45f83285cdd35bac84de"
	"e27364396ba9f6debf7cbaaf1a669e2b2854241ae07f7eca74ca8a8ba0c97472"
	"72dee13601ce38f6746eb15239999a7c56f8e1ff5eb1ec8153a1f213e4acdb29"
	"1f189c4566aa35950964647b9ec3be1a821e42b86048129c63eb7f9d4d2f5a74"
	"5481adbe161c9f6ba972c74db9e18c7aa351d3df3035cc4a673a1aa06247d1c6"
	"4ebd261a608287796e171af0ea9af5a1e3122e46672accda2484b6698c47c1a4"
)
depends=(musl ncurses)
conffiles=(/etc/inputrc)

prepare() {
	local p
	for p in ../readline83-*; do patch -p0 -i "$p"; done
}
build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-install-examples --with-curses
	make SHLIB_LIBS=-lncursesw
}
package() {
	make DESTDIR="$PKG" install
	install -Dm644 ../inputrc "$PKG/etc/inputrc"
}
