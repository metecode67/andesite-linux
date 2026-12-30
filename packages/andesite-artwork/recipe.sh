name=andesite-artwork
version=$DISTRO_VERSION
release=2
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
	./columns 2560 1440 default-dark.png
	./columns 2560 1440 default-light.png light
	./columns 1920 1080 background.png dim
	./cursors.bin cursors
	gcc $CFLAGS -Wall -Wextra $LDFLAGS -o buttons "$RECIPE/buttons.c" $f
	gcc $CFLAGS -Wall -Wextra $LDFLAGS -o dunes "$RECIPE/dunes.c" $f
	./dunes 2560 1440 dock-dark.png
	./dunes 2560 1440 dock-light.png light
	mkdir dark light dock-dark dock-light
	./buttons dark e3e8f0 7f899a
	./buttons light 1b2027 7a8494
	./buttons dock-dark ececee 55555a lights
	./buttons dock-light 1d1d1f c9c9ce lights
}

package() {
	cd "$SRC/out"
	install -Dm644 -t "$PKG/usr/share/backgrounds/andesite" default-dark.png default-light.png dock-dark.png dock-light.png
	# The same picture as in the GRUB theme (docs/logo), for splash, greeter and lock screen.
	install -Dm644 -t "$PKG/usr/share/andesite/greeter" background.png
	mkdir -p "$PKG/usr/share/icons/Andesite" "$PKG/usr/share/icons/default"
	cp -a cursors "$PKG/usr/share/icons/Andesite/cursors"
	# Title bars; colours and sizes come from andesite-session.
	local t
	for t in dark light dock-dark dock-light; do
		install -Dm644 -t "$PKG/usr/share/themes/Andesite-$t/labwc" "$t"/*.png
		echo "# Andesite, see themerc-override" > "$PKG/usr/share/themes/Andesite-$t/labwc/themerc"
	done
	printf '[Icon Theme]\nName=Andesite\nComment=Andesite cursors\n' > "$PKG/usr/share/icons/Andesite/index.theme"
	printf '[Icon Theme]\nName=Default\nInherits=Andesite\n' > "$PKG/usr/share/icons/default/index.theme"
}
