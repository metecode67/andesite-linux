name=nnn
version=5.3
release=3
summary="Terminal file manager"
url="https://github.com/jarun/nnn"
license="BSD-2-Clause"
sources=("nnn-$version.tar.gz::https://github.com/jarun/nnn/archive/refs/tags/v$version.tar.gz")
sha256=("79ee69f3ced7c0778d207df76b4d4d680636975ccda002eeb19d0917fcba3d36")
depends=(ncurses readline musl-fts bash coreutils findutils)

build() { make -j"$JOBS" O_NERD=1 LDLIBS="-lreadline -lncursesw -lfts -lpthread" PREFIX=/usr; }

check() { sh "$RECIPE/test-splitjoin.sh" "$PWD/plugins/splitjoin"; }

package() {
	make PREFIX=/usr DESTDIR="$PKG" install
	install -Dm644 misc/auto-completion/bash/nnn-completion.bash "$PKG/usr/share/bash-completion/completions/nnn"
	mkdir -p "$PKG/usr/lib/nnn"
	cp -r plugins "$PKG/usr/lib/nnn/"
}
