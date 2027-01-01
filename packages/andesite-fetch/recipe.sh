name=andesite-fetch
version=1.0
release=3
summary="Show the Andesite logo and facts about the system"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=("tree::docs/logo/andesite.txt" andesite-fetch)
depends=(bash)

check() { bash "$RECIPE/test-disk.sh" "$SRC/andesite-fetch"; }

package() {
	install -Dm 755 andesite-fetch "$PKG/usr/bin/andesite-fetch"
	install -Dm 644 andesite.txt "$PKG/usr/share/andesite/logo.txt"
}
