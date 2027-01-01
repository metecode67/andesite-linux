name=desktop-tiling
version=$DISTRO_VERSION
release=17
summary="An additional session: the tiling compositor sway with matching tools"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
depends=(sway swaybg swayidle swaylock foot fuzzel mako grim slurp wl-clipboard seatd dbus json-c notify-send doas
	iproute2 pipewire wireplumber andesite-artwork andesite-fonts coreutils grep sed gawk procps-ng util-linux nnn swayimg)
conffiles=(/etc/sway/config /etc/xdg/foot/foot.ini /etc/xdg/fuzzel/fuzzel.ini /etc/swaylock/config /etc/andesite/mako.conf)

build() {
	mkdir -p "$SRC/out"
	cd "$SRC/out"
	gcc $CFLAGS -Wall -Wextra $LDFLAGS -o desktop-status "$RECIPE/src/status.c"
	gcc $CFLAGS -Wall -Wextra $LDFLAGS -o desktop-focused "$RECIPE/src/focused.c" -ljson-c
}

check() {
	FOCUSED="$SRC/out/desktop-focused" sh "$RECIPE/test-screenshot.sh"
}

package() {
	install -Dm755 -t "$PKG/usr/bin" "$SRC"/out/* "$RECIPE"/bin/start-tiling "$RECIPE"/bin/desktop-*
	install -Dm755 "$RECIPE/bin/tiling-session" "$PKG/usr/lib/andesite/tiling-session"
	install -Dm644 "$RECIPE/share/tiling.desktop" "$PKG/usr/share/wayland-sessions/andesite-tiling.desktop"
	install -Dm644 "$RECIPE/etc/sway/config" "$PKG/etc/sway/config"
	install -dm755 "$PKG/etc/sway/config.d"
	install -Dm644 "$RECIPE/etc/foot/foot.ini" "$PKG/etc/xdg/foot/foot.ini"
	install -Dm644 "$RECIPE/etc/fuzzel/fuzzel.ini" "$PKG/etc/xdg/fuzzel/fuzzel.ini"
	install -Dm644 "$RECIPE/etc/swaylock/config" "$PKG/etc/swaylock/config"
	install -Dm644 "$RECIPE/etc/mako.conf" "$PKG/etc/andesite/mako.conf"
	install -Dm644 "$RECIPE/share/90-backlight.rules" "$PKG/usr/lib/udev/rules.d/90-backlight.rules"
}
