name=andesite-artwork
version=$DISTRO_VERSION
release=1
summary="Andesite logo, wallpaper and cursor theme"
url="https://github.com/metecode67/andesite-linux"
license="CC-BY-SA-4.0 AND MIT"
makedepends=(cairo pkgconf)

build() {
	mkdir -p "$SRC/out/cursors"
	cd "$SRC/out"
	local f="$(pkgconf --cflags --libs cairo) -lm"
	gcc $CFLAGS -Wall -Wextra $LDFLAGS -o columns "$RECIPE/columns.c" $f
	gcc $CFLAGS -Wall -Wextra $LDFLAGS -o cursors.bin "$RECIPE/cursors.c" $f
	./columns 2560 1440 columns.png
	./columns 1920 1080 columns-dim.png dim
	./cursors.bin cursors
}

package() {
	cd "$SRC/out"
	install -Dm644 -t "$PKG/usr/share/backgrounds/andesite" columns.png columns-dim.png
	mkdir -p "$PKG/usr/share/icons/Andesite" "$PKG/usr/share/icons/default"
	cp -a cursors "$PKG/usr/share/icons/Andesite/cursors"
	printf '[Icon Theme]\nName=Andesite\nComment=Andesite cursors\n' > "$PKG/usr/share/icons/Andesite/index.theme"
	printf '[Icon Theme]\nName=Default\nInherits=Andesite\n' > "$PKG/usr/share/icons/default/index.theme"
	install -Dm644 "$RECIPE/andesite.svg" "$PKG/usr/share/icons/hicolor/scalable/apps/andesite.svg"
}
