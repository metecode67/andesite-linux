name=quarry
version=1.0
release=12
summary="The Andesite Linux package manager"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=("tree::src/quarry" "tree::keys/andesite.pub" quarry.conf andesite.repo
	command-not-found.sh quarry.xml)
depends=(musl curl ca-certificates)
makedepends=(zstd linux-headers)
conffiles=(/etc/bash/bashrc.d/command-not-found.sh /etc/quarry.conf /etc/quarry.d/andesite.repo)

# Linked statically, so it can still repair a system whose C library is broken.
build() { make VERSION="$version" STATIC=-static; }

package() {
	make DESTDIR="$PKG" install
	install -Dm 644 "$SRC/quarry.conf" "$PKG/etc/quarry.conf"
	install -Dm 644 "$SRC/andesite.repo" "$PKG/etc/quarry.d/andesite.repo"
	install -Dm 644 "$SRC/andesite.pub" "$PKG/usr/share/quarry/keys/andesite.pub"
	install -Dm 644 "$SRC/command-not-found.sh" "$PKG/etc/bash/bashrc.d/command-not-found.sh"
	install -Dm 644 "$SRC/quarry.xml" "$PKG/usr/share/mime/packages/quarry.xml"
	install -Dm 644 completion.bash "$PKG/usr/share/bash-completion/completions/quarry"
	install -Dm 644 vendor/LICENCE.md "$PKG/usr/share/licenses/quarry/monocypher.md"
}
